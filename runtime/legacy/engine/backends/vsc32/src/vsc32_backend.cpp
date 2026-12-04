#include "gehenna/adel/backends/vsc32_backend.h"

#include "gehenna/adel/backends/sc88_dry_voice.h"
#include "gehenna/adel/backends/sc88_realtime.h"
#include "gehenna/adel/backends/vsc32_pitch.h"
#include "gehenna/adel/backends/vsc32_waveset.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace gehenna::adel::backends {
namespace {

constexpr std::size_t headerBytes = 0x34U;
constexpr std::size_t toneTableOffset = 0x34U;
constexpr std::size_t toneTableEnd = 0x4f1d4U;
constexpr std::size_t toneStride = 216U;
constexpr std::size_t toneCommonBytes = 32U;
constexpr std::size_t tonePartialBytes = 92U;
constexpr std::size_t multisampleTableOffset = 0x4f1d4U;
constexpr std::size_t multisampleTableEnd = 0x56704U;
constexpr std::size_t multisampleStride = 60U;
constexpr std::size_t descriptorTableOffset = 0x56704U;
constexpr std::size_t descriptorTableEnd = 0x5c4c4U;
constexpr std::size_t descriptorStride = 16U;
constexpr std::size_t variationTableOffset = 0x5c4c4U;
constexpr std::size_t variationTableBytes = 128U * 128U * 2U;
constexpr double sharedDryPointClockHz = 32'000.0;
constexpr Vsc32WaveSetGeometryContract waveSetGeometryContract{};
static_assert(waveSetGeometryContract.valid());
static_assert(waveSetGeometryContract.headerBytes == headerBytes);
static_assert(waveSetGeometryContract.toneTableOffset == toneTableOffset);
static_assert(waveSetGeometryContract.toneStride == toneStride);
static_assert(waveSetGeometryContract.multisampleTableOffset ==
              multisampleTableOffset);
static_assert(waveSetGeometryContract.multisampleStride == multisampleStride);
static_assert(waveSetGeometryContract.descriptorTableOffset ==
              descriptorTableOffset);
static_assert(waveSetGeometryContract.descriptorStride == descriptorStride);
static_assert(waveSetGeometryContract.variationTableOffset ==
              variationTableOffset);
static_assert(waveSetGeometryContract.variationEntryCount *
                  waveSetGeometryContract.variationEntryBytes ==
              variationTableBytes);

struct ExpectedGeometry {
  std::size_t tones{};
  std::size_t multisamples{};
  std::size_t descriptors{};
  std::size_t mappedPatches{};
  GsToneMap routeMap{GsToneMap::sc88};
};

[[nodiscard]] constexpr ExpectedGeometry expectedGeometry(
    const Vsc32Profile profile) noexcept {
  const auto toExpected = [](const Vsc32ProfileTableGeometry table)
      constexpr noexcept {
    return ExpectedGeometry{table.toneCount, table.multisampleCount,
                            table.descriptorCount, table.mappedPatchCount,
                            table.routeMap};
  };
  switch (profile) {
    case Vsc32Profile::sc55:
      return toExpected(waveSetGeometryContract.sc55);
    case Vsc32Profile::sc88:
      return toExpected(waveSetGeometryContract.sc88);
    case Vsc32Profile::sc88pro:
      return toExpected(waveSetGeometryContract.sc88pro);
  }
  return {};
}

[[nodiscard]] bool validateCatalogIdentity(
    const std::span<const Sc88DryAlphaPatch> patches) noexcept {
  if (patches.empty()) return false;
  std::array<std::size_t, 3U> counts{};
  bool first = true;
  std::tuple<GsToneMap, std::uint8_t, std::uint8_t> previous{};
  for (const auto& patch : patches) {
    std::size_t profileIndex{};
    switch (patch.toneMap) {
      case GsToneMap::sc88: profileIndex = 0U; break;
      case GsToneMap::sc88Pro: profileIndex = 1U; break;
      case GsToneMap::sc8820: profileIndex = 2U; break;
      default: return false;
    }
    if (patch.partialCount == 0U || patch.partialCount > patch.partials.size())
      return false;
    const auto identity =
        std::tuple{patch.toneMap, patch.bankMsb, patch.program};
    if (!first && !(previous < identity)) return false;
    previous = identity;
    first = false;
    ++counts[profileIndex];
  }
  return counts[0] == expectedGeometry(Vsc32Profile::sc55).mappedPatches &&
      counts[1] == expectedGeometry(Vsc32Profile::sc88).mappedPatches &&
      counts[2] == expectedGeometry(Vsc32Profile::sc88pro).mappedPatches;
}

[[nodiscard]] std::uint8_t byteAt(
    const std::span<const std::byte> bytes,
    const std::size_t offset) noexcept {
  return std::to_integer<std::uint8_t>(bytes[offset]);
}

[[nodiscard]] std::uint16_t readU16(
    const std::span<const std::byte> bytes,
    const std::size_t offset) noexcept {
  return static_cast<std::uint16_t>(byteAt(bytes, offset)) |
      static_cast<std::uint16_t>(byteAt(bytes, offset + 1U) << 8U);
}

[[nodiscard]] std::uint32_t readU24(
    const std::span<const std::byte> bytes,
    const std::size_t offset) noexcept {
  return static_cast<std::uint32_t>(byteAt(bytes, offset)) |
      (static_cast<std::uint32_t>(byteAt(bytes, offset + 1U)) << 8U) |
      (static_cast<std::uint32_t>(byteAt(bytes, offset + 2U)) << 16U);
}

struct DecodedBank {
  std::vector<std::byte> bytes;
  std::size_t pcmOffset{};
  std::string error;

  [[nodiscard]] explicit operator bool() const noexcept {
    return error.empty() && !bytes.empty() && pcmOffset < bytes.size();
  }
};

[[nodiscard]] DecodedBank decodeBank(
    const std::span<const std::byte> source) {
  DecodedBank result;
  const auto layout = inspectVsc32Container(source);
  if (!waveSetGeometryContract.valid() || !layout.structurallyValid ||
      layout.pcmOffset <= 0x54U ||
      layout.pcmOffset < variationTableOffset + variationTableBytes) {
    result.error = "VSC definition geometry is incomplete";
    return result;
  }
  result.bytes.assign(source.begin(), source.end());
  result.pcmOffset = layout.pcmOffset;
  const std::array key{
      byteAt(source, 80U), byteAt(source, 81U),
      byteAt(source, 82U), byteAt(source, 83U)};
  for (std::size_t index = headerBytes; index < result.bytes.size(); ++index) {
    result.bytes[index] ^= static_cast<std::byte>(key[index % key.size()]);
  }

  std::size_t positionA = layout.pcmOffset;
  std::size_t positionB = layout.pcmOffset;
  std::size_t positionC = layout.pcmOffset;
  while (positionA < result.bytes.size()) {
    std::swap(result.bytes[positionA], result.bytes[positionB]);
    ++positionA;
    positionB += 256U;
    if (positionB >= result.bytes.size()) {
      ++positionC;
      positionB = positionC;
    }
  }

  return result;
}

[[nodiscard]] std::size_t countNamedRecords(
    const std::span<const std::byte> definition,
    const std::size_t begin,
    const std::size_t end,
    const std::size_t stride) noexcept {
  std::size_t count{};
  for (auto offset = begin; offset + stride <= end; offset += stride) {
    if (byteAt(definition, offset) == 0U) break;
    ++count;
  }
  return count;
}

[[nodiscard]] std::size_t countDescriptors(
    const std::span<const std::byte> definition) noexcept {
  std::size_t count{};
  for (auto offset = descriptorTableOffset;
       offset + descriptorStride <= descriptorTableEnd;
       offset += descriptorStride) {
    if (readU16(definition, offset + 6U) == 0U) break;
    ++count;
  }
  return count;
}

[[nodiscard]] bool prepareWaves(
    const std::span<const std::byte> definition,
    const std::span<const std::byte> pcm,
    const std::size_t descriptorCount,
    std::vector<Sc88PreparedDryWave>& waves,
    std::vector<Vsc32SampleDescriptor>& descriptors,
    std::string& error) {
  waves.reserve(waves.size() + descriptorCount);
  descriptors.reserve(descriptors.size() + descriptorCount);
  for (std::size_t index = 0U; index < descriptorCount; ++index) {
    const auto offset = descriptorTableOffset + index * descriptorStride;
    const auto sampleStart = static_cast<std::size_t>(
        readU24(definition, offset + 1U));
    const auto sampleLength = static_cast<std::size_t>(
        readU16(definition, offset + 6U));
    const auto loopLength = static_cast<std::size_t>(
        readU16(definition, offset + 8U));
    const auto loopMode = byteAt(definition, offset + 10U);
    Vsc32SampleDescriptor descriptor;
    descriptor.pcmOffset = static_cast<std::uint32_t>(sampleStart);
    descriptor.sampleLength = static_cast<std::uint32_t>(sampleLength);
    descriptor.rootKey = byteAt(definition, offset + 11U);
    descriptor.initialTuningTenthsCent =
        static_cast<std::int16_t>(readU16(definition, offset + 12U));
    descriptor.fineVolume = static_cast<std::int8_t>(byteAt(definition, offset));
    descriptor.looped = loopMode != 2U;
    if (descriptor.looped) {
      if (loopLength > sampleLength) {
        error = "VSC waveform descriptor has an invalid loop length";
        return false;
      }
      descriptor.loopStart = static_cast<std::uint32_t>(sampleLength - loopLength);
      descriptor.loopEnd = static_cast<std::uint32_t>(sampleLength);
    }
    if (!descriptor.valid(pcm.size())) {
      error = "VSC waveform descriptor violated typed bounds";
      return false;
    }
    if (sampleStart >= pcm.size() || sampleLength >= pcm.size() - sampleStart) {
      error = "VSC waveform descriptor escaped decoded PCM";
      return false;
    }

    Sc88PreparedDryWave wave;
    const auto sampleGain = std::sqrt(
        static_cast<float>(byteAt(definition, offset)) / 127.0F);
    wave.points.reserve(sampleLength + 1U);
    for (std::size_t point = 0U; point <= sampleLength; ++point) {
      std::int8_t signedSample{};
      if (!Vsc32PcmPlaybackReader::readSigned8(
              pcm, sampleStart + point, signedSample)) {
        error = "VSC waveform PCM point escaped decoded payload";
        return false;
      }
      wave.points.push_back(
          static_cast<float>(signedSample) / 128.0F * sampleGain);
    }
    wave.deltas.assign(wave.points.size(), 0);
    wave.predictorScale = 1.0F;
    wave.rootKey = byteAt(definition, offset + 11U);
    wave.absolutePcm = true;
    if (loopMode == 2U) {
      wave.playbackMode = Sc88SamplePlaybackMode::oneShot;
      wave.loopStartPoint = 0U;
    } else if (loopMode <= 1U && loopLength <= sampleLength) {
      wave.loopStartPoint = sampleLength - loopLength;
      wave.playbackMode = loopMode == 0U
          ? Sc88SamplePlaybackMode::forwardLoop
          : Sc88SamplePlaybackMode::pingPongLoop;
    } else {
      error = "VSC waveform descriptor has an unsupported loop mode";
      return false;
    }
    if (!wave.valid()) {
      error = "VSC waveform preparation produced an invalid wave";
      return false;
    }
    waves.push_back(std::move(wave));
    descriptors.push_back(descriptor);
  }
  return true;
}

[[nodiscard]] std::size_t zoneFor(
    const std::span<const std::byte> definition,
    const std::size_t multisampleOffset,
    const int key) noexcept {
  for (std::size_t zone = 0U; zone < 16U; ++zone) {
    const auto high = byteAt(definition, multisampleOffset + 12U + zone);
    if (key <= high || high >= 0x7fU) return zone;
  }
  return 15U;
}

[[nodiscard]] bool preparePatches(
    const std::span<const std::byte> definition,
    const ExpectedGeometry geometry,
    const std::size_t waveBase,
    std::vector<Sc88DryAlphaPatch>& patches,
    std::string& error) {
  std::size_t mappedPatches{};
  for (std::uint16_t bank = 0U; bank < 128U; ++bank) {
    for (std::uint16_t program = 0U; program < 128U; ++program) {
      const auto reference = readU16(
          definition, variationTableOffset +
              (static_cast<std::size_t>(bank) * 128U + program) * 2U);
      if (reference == 0xffffU) continue;
      if (reference >= geometry.tones) {
        error = "VSC variation table references an absent tone";
        return false;
      }
      const auto toneOffset = toneTableOffset +
          static_cast<std::size_t>(reference) * toneStride;
      const auto partialMask = byteAt(definition, toneOffset + 18U) & 0x03U;
      Sc88DryAlphaPatch patch;
      patch.toneMap = geometry.routeMap;
      patch.bankMsb = static_cast<std::uint8_t>(bank);
      patch.program = static_cast<std::uint8_t>(program);
      for (std::size_t slot = 0U; slot < 2U; ++slot) {
        if ((partialMask & (1U << slot)) == 0U) continue;
        const auto partialOffset = toneOffset + toneCommonBytes +
            slot * tonePartialBytes;
        const auto multisample = readU16(definition, partialOffset + 2U);
        if (multisample == 0xffffU) continue;
        if (multisample >= geometry.multisamples ||
            patch.partialCount >= patch.partials.size()) {
          error = "VSC tone references an absent multisample";
          return false;
        }
        auto& partial = patch.partials[patch.partialCount];
        partial.source = Sc88DryAlphaSource::vsc32;
        partial.vsc32ToneLevel = byteAt(definition, toneOffset + 12U);
        for (std::size_t raw = 0U; raw < partial.vsc32Parameters.size(); ++raw)
          partial.vsc32Parameters[raw] = byteAt(definition, partialOffset + raw);
        partial.forensics.pan = static_cast<std::int8_t>(
            static_cast<int>(partial.vsc32Parameters[9U]) - 64);
        partial.forensics.rawPitchKeyFollow = static_cast<std::int16_t>(
            std::clamp(
                (static_cast<int>(partial.vsc32Parameters[13U]) - 64) *
                    16384 / 10,
                -32768, 32767));

        std::size_t preparedNotes{};
        const auto multisampleOffset = multisampleTableOffset +
            static_cast<std::size_t>(multisample) * multisampleStride;
        for (std::uint16_t note = 0U; note < 128U; ++note) {
          const auto selectionKey = std::clamp(
              static_cast<int>(note) +
                  static_cast<int>(partial.vsc32Parameters[10U]) -
                  static_cast<int>(partial.vsc32Parameters[1U]),
              0, 127);
          const auto zone = zoneFor(definition, multisampleOffset, selectionKey);
          const auto descriptor = readU16(
              definition, multisampleOffset + 28U + zone * 2U);
          if (descriptor == 0xffffU) continue;
          if (descriptor >= geometry.descriptors ||
              waveBase + descriptor >= sc88DryAlphaMissingWave) {
            error = "VSC multisample references an absent waveform descriptor";
            return false;
          }
          const auto descriptorOffset = descriptorTableOffset +
              static_cast<std::size_t>(descriptor) * descriptorStride;
          const auto rootKey = byteAt(definition, descriptorOffset + 11U);
          const auto pitchInitial = readU16(definition, descriptorOffset + 12U);
          const auto pitchCents = vsc32StaticPitchCents({
              static_cast<std::uint8_t>(note),
              static_cast<std::uint8_t>(note),
              partial.vsc32Parameters[10U],
              partial.vsc32Parameters[11U],
              partial.vsc32Parameters[13U],
              rootKey,
              pitchInitial,
              0.0,
              0.0});
          const auto pointClockRatio =
              vsc32PcmClockHz / sharedDryPointClockHz;
          auto& binding = partial.notes[note];
          binding.waveIndex = static_cast<std::uint16_t>(waveBase + descriptor);
          binding.directInitialPitchRatio = pointClockRatio *
              vsc32PitchRatio(pitchCents);
          // VSC.vxd never copies descriptor +0x0E into the pitch block and has
          // no first-loop tuning substitution. Attack and loop use one pitch.
          binding.directSustainPitchRatio = binding.directInitialPitchRatio;
          ++preparedNotes;
        }
        if (preparedNotes != 0U) ++patch.partialCount;
      }
      if (patch.partialCount == 0U) {
        error = "VSC mapped tone did not yield a playable partial";
        return false;
      }
      patches.push_back(std::move(patch));
      ++mappedPatches;
    }
  }
  if (mappedPatches != geometry.mappedPatches) {
    error = "VSC mapped patch count drifted";
    return false;
  }
  return true;
}

class Vsc32Model final : public PreparedModel {
public:
  Vsc32Model(BackendDescriptor descriptor,
             std::vector<RomFingerprint> fingerprints,
             std::vector<Sc88PreparedDryWave> waves,
             std::vector<Sc88DryAlphaPatch> patches,
             std::vector<Vsc32SampleDescriptor> descriptors,
             Vsc32PreparedModelContract preparedModel)
    : descriptor_(std::move(descriptor)), fingerprints_(std::move(fingerprints)),
      waves_(std::move(waves)), patches_(std::move(patches)),
      descriptors_(std::move(descriptors)),
      featureContract_(vsc32FeatureContractDefaults),
      preparedModel_(preparedModel) {
    featureContract_.preparedModel = preparedModel_;
  }

  const BackendDescriptor& backend() const noexcept override { return descriptor_; }
  std::string_view modelId() const noexcept override { return "roland.vsc32.v3.2.family"; }
  std::string_view displayName() const noexcept override {
    return "Roland Virtual Sound Canvas 3.2 audible software family";
  }
  std::span<const RomFingerprint> fingerprints() const noexcept override {
    return fingerprints_;
  }
  [[nodiscard]] std::span<const Sc88PreparedDryWave> waves() const noexcept {
    return waves_;
  }
  [[nodiscard]] std::span<const Sc88DryAlphaPatch> patches() const noexcept {
    return patches_;
  }
  [[nodiscard]] std::span<const Vsc32SampleDescriptor> descriptors() const noexcept {
    return descriptors_;
  }
  [[nodiscard]] const Sc88DryInterpolationKernel& interpolationKernel() const noexcept {
    return interpolationKernel_;
  }
  [[nodiscard]] const Vsc32FeatureContractSet& featureContract() const noexcept {
    return featureContract_;
  }
  [[nodiscard]] const Vsc32PreparedModelContract& preparedModel() const noexcept {
    return preparedModel_;
  }

private:
  BackendDescriptor descriptor_;
  std::vector<RomFingerprint> fingerprints_;
  Sc88DryInterpolationKernel interpolationKernel_;
  std::vector<Sc88PreparedDryWave> waves_;
  std::vector<Sc88DryAlphaPatch> patches_;
  std::vector<Vsc32SampleDescriptor> descriptors_;
  Vsc32FeatureContractSet featureContract_{};
  Vsc32PreparedModelContract preparedModel_{};
};

// The shared dry renderer remains MIDI-1-only at the protocol boundary. SysEx
// enters the VSC32 ADEL reducer and is handed off as typed, source-bound state
// and event-boundary voice-value frames; raw protocol bytes are never
// forwarded to delegated SC-88 renderers. Owner waveform/DSP adoption is
// still a separate boundary.
// Two fixed delegates remain source-port-local; module-scoped global frames are
// applied separately, so single-module mode shares global state without
// collapsing the two source-port voice states.
class Vsc32EngineAdapter final : public EngineInstance {
public:
  Vsc32EngineAdapter(
      std::array<std::unique_ptr<EngineInstance>, midiPortCount> delegates,
                     const std::uint32_t maximumBlockSize,
                     const Vsc32PerformanceSettings performance)
      : delegates_(std::move(delegates)), maximumBlockSize_(maximumBlockSize),
        performance_(performance) {
    for (auto& buffer : moduleLeft_) buffer.resize(maximumBlockSize_);
    for (auto& buffer : moduleRight_) buffer.resize(maximumBlockSize_);
    stagedLeft_.resize(maximumBlockSize_);
    stagedRight_.resize(maximumBlockSize_);
    // The Performance page permits the owner's 128-record range; the native
    // realtime projection has 64 fixed slots, so bind the smaller effective
    // ceiling without allocating or exposing owner storage.
    (void)projectionCache_.setPolyphonyLimit(performance_.maxPolyphony);
    (void)resetGuardClock_.setSampleRate(performance_.sampleRate);
  }

  [[nodiscard]] RenderStatus render(const RenderBlock block) noexcept override {
    for (const auto& delegate : delegates_)
      if (delegate == nullptr) return RenderStatus::backendFailure;
    if (block.left.size() != block.right.size() ||
        block.left.size() > maximumBlockSize_)
      return RenderStatus::invalidBuffer;
    if (block.events.size() > filteredEvents_.size())
      return RenderStatus::invalidBuffer;
    for (std::size_t module = 0U; module < midiPortCount; ++module)
      blockInitialGlobals_[module] =
          projectionCache_.globalControlFrame(module, performance_);
    projectionTimeline_.reset();
    sysexPartProjectionConsumer_.reset();
    sysexDrumProjectionConsumer_.reset();
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (const auto& event : block.events) {
      if (event.sampleOffset > block.left.size() ||
          (!first && event.sampleOffset < previousOffset))
        return RenderStatus::eventOrderViolation;
      if (event.sourcePort >= midiPortCount)
        return RenderStatus::unsupportedEvent;
      previousOffset = event.sampleOffset;
      first = false;
      if (event.type == EventType::midi1) {
        if (event.midiSize > event.midi.size() ||
            !Vsc32Midi1MessageContract::valid(
                std::span<const std::uint8_t>{event.midi}.first(event.midiSize)))
          return RenderStatus::unsupportedEvent;
      } else if (event.type != EventType::sysex) {
        return RenderStatus::unsupportedEvent;
      }
    }
    if (!Vsc32ResetBoundaryPlanner::plan(
            block.events, block.left.size(), resetSegments_, resetSegmentCount_))
      return RenderStatus::invalidBuffer;
    std::size_t filteredCount = 0U;
    std::size_t drumValueCount = 0U;
    std::size_t sysexValueCount = 0U;
    std::size_t sysexVoiceValueCount = 0U;
    std::size_t sysexAudioDispatchCount = 0U;
    std::size_t rendererEventValueCount = 0U;
    drumValueFrames_.fill({});
    sysexValueFrames_.fill({});
    sysexVoiceValueFrames_.fill({});
    sysexAudioDispatchFrames_.fill({});
    rendererEventValueFrames_.fill({});
    filteredPrefix_[0] = 0U;
    std::uint32_t resetGuardCursor = 0U;
    for (std::size_t eventIndex = 0U; eventIndex < block.events.size();
         ++eventIndex) {
      const auto& event = block.events[eventIndex];
      const auto elapsedFrames = event.sampleOffset - resetGuardCursor;
      if (elapsedFrames != 0U)
        projectionCache_.advanceTimeMs(
            resetGuardClock_.advanceFrames(elapsedFrames));
      resetGuardCursor = event.sampleOffset;
      if (event.type == EventType::sysex) {
        // Keep raw SysEx out of the delegated MIDI-1 renderer. The reducer and
        // timeline retain the typed state boundary; after the complete
        // projection snapshot is validated, the adapter emits source-bound
        // voice-value frames for melodic voices present in the synchronized
        // block snapshot. Per-boundary lifecycle history is not fabricated;
        // drum writes remain state-only until a note-on supplies velocity.
        if (!projectionTimeline_.append(projectionCache_, event.sourcePort, event,
                                        performance_))
          return RenderStatus::unsupportedEvent;
        const auto& sysexBoundary = projectionTimeline_.boundary(
            projectionTimeline_.size() - 1U);
        if (sysexBoundary.sysexStateReady &&
            sysexBoundary.sysexState.renderer.target.kind ==
                Vsc32SysExTargetKind::part &&
            !sysexPartProjectionConsumer_.append(
                sysexBoundary.sysexState.renderer, projectionCache_.state(),
                sysexBoundary.sampleOffset))
          return RenderStatus::backendFailure;
        if (sysexBoundary.sysexStateReady &&
            sysexBoundary.sysexState.renderer.target.kind ==
                Vsc32SysExTargetKind::drum &&
            !sysexDrumProjectionConsumer_.append(
                sysexBoundary.sysexState, sysexBoundary.sampleOffset))
          return RenderStatus::backendFailure;
        if (sysexBoundary.sysexStateReady &&
            sysexBoundary.sysexState.renderer.target.kind ==
                Vsc32SysExTargetKind::part) {
          // Capture the lifecycle snapshot at the same event boundary as the
          // SysEx reducer write. This avoids joining a part write to a voice
          // that only becomes active later in the block.
          for (std::size_t voiceIndex = 0U;
               voiceIndex < Vsc32RealtimeProjectionConsumer::voiceCapacity;
               ++voiceIndex) {
            const auto voiceFrame = Vsc32SysExVoiceJoin::resolvePart(
                sysexBoundary.sysexState.renderer,
                projectionCache_.voiceAllocator().voice(voiceIndex),
                sysexBoundary.sampleOffset);
            if (!voiceFrame.valid()) continue;
            if (sysexVoiceValueCount >= sysexVoiceValueFrames_.size())
              return RenderStatus::backendFailure;
            sysexVoiceValueFrames_[sysexVoiceValueCount++] =
                Vsc32SysExVoiceFrame::fromPart(voiceFrame);
          }
        }
        filteredPrefix_[eventIndex + 1U] =
            static_cast<std::uint16_t>(filteredCount);
        continue;
      }
      const auto status = event.midi[0];
      const auto channel = static_cast<std::uint8_t>(status & 0x0fU);
      const auto sourcePort = static_cast<std::size_t>(event.sourcePort);
      const bool quietIntervalBlocked =
          projectionCache_.gm1ResetGuardActive() &&
          !Vsc32ResetBoundaryPlanner::isResetEvent(event);
       if (!projectionTimeline_.append(projectionCache_, sourcePort, event,
                                       performance_))
         return RenderStatus::unsupportedEvent;
       const auto& eventBoundary = projectionTimeline_.boundary(
           projectionTimeline_.size() - 1U);
       auto route = Vsc32ReceiveChannelRouter::resolve(
           projectionCache_.state(), sourcePort, channel, event);
       const auto command = static_cast<std::uint8_t>(status & 0xf0U);
       if (command == 0xc0U)
         Vsc32ProgramDelegationGuard::filter(
             Vsc32ProgramDelegationContract{}, projectionCache_.state(),
             sourcePort, command, route);
       const auto dispatchDescriptor = eventBoundary.rendererEventReady
           ? Vsc32RendererEventDescriptor::from(
                 eventBoundary.rendererEvent, eventBoundary.sampleOffset,
                 route.targetMask)
           : Vsc32RendererEventDescriptor{};
       if (eventBoundary.rendererEventReady &&
           !Vsc32RendererEventDispatchPolicy::dispatchable(
               dispatchDescriptor, route)) {
         filteredPrefix_[eventIndex + 1U] =
             static_cast<std::uint16_t>(filteredCount);
         continue;
       }
      if (quietIntervalBlocked || route.empty()) {
        // Keep the prefix map aligned even when the reducer records a
        // diagnostic-only boundary.  Otherwise a reset segment after a
        // masked/quiet event could select the wrong filtered range.
        filteredPrefix_[eventIndex + 1U] =
            static_cast<std::uint16_t>(filteredCount);
        continue;
      }
      const auto delegatedRoute = Vsc32DelegatedPortRoute::bind(
          sourcePort, projectionCache_.moduleForPort(sourcePort));
      if (!delegatedRoute.valid()) return RenderStatus::backendFailure;
      if (command == 0x90U && event.midiSize >= 3U && event.midi[2] != 0U &&
          route.valid()) {
        for (std::size_t target = 0U; target < midiChannelCount; ++target) {
          if (!route.targets(target) ||
              !projectionCache_.projection(sourcePort, target).drumPart)
            continue;
          if (drumValueCount >= drumValueFrames_.size())
            return RenderStatus::backendFailure;
          const auto key = captureVsc32DrumKeyProjection(
              projectionCache_.state(), sourcePort, target, event.midi[1]);
          const auto resolution =
              Vsc32DrumVoiceResolver::resolve(key, event.midi[2]);
          const auto frame = Vsc32DrumVoiceValueJoin::resolve(
              resolution,
              projectionCache_.globalControlFrameForPort(sourcePort, performance_),
              event.sampleOffset);
          if (!frame.valid()) return RenderStatus::backendFailure;
          drumValueFrames_[drumValueCount++] = frame;
        }
      }
      // Capture the melodic delegate route at the same event boundary as the
      // receive-channel projection.  Re-evaluating drum state later during
      // segment materialization would misclassify notes when a SysEx part
      // transition occurs mid-block.
      Vsc32DrumDelegateRoutingGuard::filter(
          projectionCache_.state(), sourcePort, event, route);
      if (route.empty()) {
        filteredPrefix_[eventIndex + 1U] =
            static_cast<std::uint16_t>(filteredCount);
        continue;
      }
      if (filteredCount >= filteredEvents_.size())
        return RenderStatus::backendFailure;
      filteredEvents_[filteredCount++] = event;
      // Delegate selection follows source port even when both ports share one
      // GS module. Module-scoped globals are applied by applyModuleMix below.
      filteredModules_[filteredCount - 1U] =
          delegatedRoute.delegatePort;
      filteredRouteMasks_[filteredCount - 1U] = route.targetMask;
      filteredPrefix_[eventIndex + 1U] =
          static_cast<std::uint16_t>(filteredCount);
    }
    if (!projectionConsumer_.sync(projectionCache_, performance_))
      return RenderStatus::backendFailure;
    if (!projectionConsumer_.syncTimeline(projectionTimeline_))
      return RenderStatus::backendFailure;
    for (std::size_t index = 0U; index < projectionTimeline_.size(); ++index) {
      if (!projectionConsumer_.rendererEventReady(index)) continue;
      if (rendererEventValueCount >= rendererEventValueFrames_.size())
        return RenderStatus::backendFailure;
      rendererEventValueFrames_[rendererEventValueCount++] =
          projectionConsumer_.rendererEvent(index);
    }
    if (!rendererEventValueConsumer_.sync(
            std::span<const Vsc32RendererEventDescriptor>{
                rendererEventValueFrames_}
                .first(rendererEventValueCount)))
      return RenderStatus::backendFailure;
    for (std::size_t index = 0U; index < projectionTimeline_.size(); ++index) {
      if (!projectionConsumer_.sysexStateReady(index)) continue;
      if (sysexValueCount >= sysexValueFrames_.size())
        return RenderStatus::backendFailure;
      const auto& sysexState = projectionConsumer_.sysexState(index);
      const auto sampleOffset = projectionTimeline_.boundary(index).sampleOffset;
      const auto frame = Vsc32SysExValueJoin::resolve(sysexState, sampleOffset);
      if (!frame.valid()) return RenderStatus::backendFailure;
      sysexValueFrames_[sysexValueCount++] = frame;
      if (sysexAudioDispatchCount >= sysexAudioDispatchFrames_.size())
        return RenderStatus::backendFailure;
      const auto dispatch = Vsc32SysExAudioDispatchPolicy::classify(sysexState);
      if (!dispatch.valid()) return RenderStatus::backendFailure;
      auto timedDispatch = dispatch;
      timedDispatch.sampleOffset =
          projectionTimeline_.boundary(index).sampleOffset;
      sysexAudioDispatchFrames_[sysexAudioDispatchCount++] = timedDispatch;
    }
    std::size_t voiceRequestCount = 0U;
    for (std::size_t index = 0U;
         index < Vsc32RealtimeProjectionConsumer::voiceCapacity; ++index) {
      if (projectionConsumer_.voice(index).lifecycle ==
          Vsc32VoiceLifecycle::free)
        continue;
      if (voiceRequestCount >= voiceRequests_.size())
        return RenderStatus::backendFailure;
      voiceRequests_[voiceRequestCount++] =
          projectionConsumer_.voiceRenderRequest(index);
    }
    if (!voiceValueConsumer_.sync(
            std::span<const Vsc32VoiceRenderRequest>{voiceRequests_}
                .first(voiceRequestCount)))
      return RenderStatus::backendFailure;
    // Keep every narrow ADEL voice-value boundary live at the production
    // adapter, rather than treating the aggregate request as a test-only
    // projection.  Each join is resolved from the same event-bound request
    // snapshot and each fixed consumer validates before publishing, so a
    // malformed sub-frame cannot reach the delegated renderer or leave a
    // partially updated handoff visible.
    voicePitchValueFrames_.fill({});
    voiceModulationValueFrames_.fill({});
    voiceToneModifyValueFrames_.fill({});
    voicePedalValueFrames_.fill({});
    voiceEffectValueFrames_.fill({});
    voiceSelectorValueFrames_.fill({});
    voiceCursorValueFrames_.fill({});
    voicePortamentoValueFrames_.fill({});
    voicePartValueFrames_.fill({});
    for (std::size_t index = 0U; index < voiceRequestCount; ++index) {
      const auto& request = voiceRequests_[index];
      voicePitchValueFrames_[index] =
          Vsc32VoicePitchValueJoin::resolve(request);
      voiceModulationValueFrames_[index] =
          Vsc32VoiceModulationValueJoin::resolve(request);
      voiceToneModifyValueFrames_[index] =
          Vsc32VoiceToneModifyValueJoin::resolve(request);
      voicePedalValueFrames_[index] =
          Vsc32VoicePedalValueJoin::resolve(request);
      voiceEffectValueFrames_[index] =
          Vsc32VoiceEffectValueJoin::resolve(request);
      voiceSelectorValueFrames_[index] =
          Vsc32VoiceSelectorValueJoin::resolve(request);
      voiceCursorValueFrames_[index] =
          Vsc32VoiceCursorValueJoin::resolve(request);
      voicePortamentoValueFrames_[index] =
          Vsc32VoicePortamentoValueJoin::resolve(request);
      voicePartValueFrames_[index] =
          Vsc32VoicePartValueJoin::resolve(request);
    }
    if (!voicePitchValueConsumer_.sync(
            std::span<const Vsc32VoicePitchValueFrame>{voicePitchValueFrames_}
                .first(voiceRequestCount)) ||
        !voiceModulationValueConsumer_.sync(
            std::span<const Vsc32VoiceModulationValueFrame>{
                voiceModulationValueFrames_}.first(voiceRequestCount)) ||
        !voiceToneModifyValueConsumer_.sync(
            std::span<const Vsc32VoiceToneModifyValueFrame>{
                voiceToneModifyValueFrames_}.first(voiceRequestCount)) ||
        !voicePedalValueConsumer_.sync(
            std::span<const Vsc32VoicePedalValueFrame>{voicePedalValueFrames_}
                .first(voiceRequestCount)) ||
        !voiceEffectValueConsumer_.sync(
            std::span<const Vsc32VoiceEffectValueFrame>{voiceEffectValueFrames_}
                .first(voiceRequestCount)) ||
        !voiceSelectorValueConsumer_.sync(
            std::span<const Vsc32VoiceSelectorValueFrame>{
                voiceSelectorValueFrames_}.first(voiceRequestCount)) ||
        !voiceCursorValueConsumer_.sync(
            std::span<const Vsc32VoiceCursorValueFrame>{voiceCursorValueFrames_}
                .first(voiceRequestCount)) ||
        !voicePortamentoValueConsumer_.sync(
            std::span<const Vsc32VoicePortamentoValueFrame>{
                voicePortamentoValueFrames_}.first(voiceRequestCount)) ||
        !voicePartValueConsumer_.sync(
            std::span<const Vsc32VoicePartValueFrame>{voicePartValueFrames_}
                .first(voiceRequestCount)))
      return RenderStatus::backendFailure;
    if (!drumValueConsumer_.sync(
            std::span<const Vsc32DrumVoiceValueFrame>{drumValueFrames_}
                .first(drumValueCount)))
      return RenderStatus::backendFailure;
    if (!sysexValueConsumer_.sync(
            std::span<const Vsc32SysExValueFrame>{sysexValueFrames_}
                .first(sysexValueCount)))
      return RenderStatus::backendFailure;
    if (!sysexVoiceValueConsumer_.sync(
            std::span<const Vsc32SysExVoiceFrame>{sysexVoiceValueFrames_}
                .first(sysexVoiceValueCount)))
      return RenderStatus::backendFailure;
    if (!sysexAudioDispatchConsumer_.sync(
            std::span<const Vsc32SysExAudioDispatchFrame>{
                sysexAudioDispatchFrames_}
                .first(sysexAudioDispatchCount)))
      return RenderStatus::backendFailure;
    for (std::size_t segmentIndex = 0U;
         segmentIndex < resetSegmentCount_; ++segmentIndex) {
      const auto& segment = resetSegments_[segmentIndex];
      const auto begin = static_cast<std::size_t>(
          filteredPrefix_[segment.eventBegin]);
      const auto end = static_cast<std::size_t>(
          filteredPrefix_[segment.eventEnd]);
      if (begin > end || end > filteredCount ||
          segment.endFrame > block.left.size())
        return RenderStatus::backendFailure;
      const auto segmentFrames =
          static_cast<std::size_t>(segment.endFrame - segment.startFrame);
      for (std::size_t module = 0U; module < midiPortCount; ++module) {
        const auto delegatedRoute = Vsc32DelegatedPortRoute::bind(
            module, projectionCache_.moduleForPort(module));
        if (!delegatedRoute.valid()) return RenderStatus::backendFailure;
        if (segmentFrames > moduleLeft_[module].size())
          return RenderStatus::backendFailure;
        std::size_t moduleEventCount = 0U;
        for (std::size_t index = begin; index < end; ++index) {
          const auto& event = filteredEvents_[index];
          if (event.sampleOffset < segment.startFrame ||
              event.sampleOffset > segment.endFrame)
            return RenderStatus::backendFailure;
          if (filteredModules_[index] != module) continue;
          const auto route = Vsc32ReceiveChannelRouteFrame{
              event.sourcePort,
              static_cast<std::uint8_t>(event.midi[0] & 0x0fU),
              filteredRouteMasks_[index]};
          if (!Vsc32DelegatedEventRouter::materialize(
                  event, route, segment.startFrame,
                  std::span<RenderEvent>{moduleEvents_[module]},
                  moduleEventCount))
            return RenderStatus::backendFailure;
        }
        std::fill_n(moduleLeft_[module].data(), segmentFrames, 0.0F);
        std::fill_n(moduleRight_[module].data(), segmentFrames, 0.0F);
        const auto status = delegates_[module]->render({
            std::span<float>{moduleLeft_[module]}.first(segmentFrames),
            std::span<float>{moduleRight_[module]}.first(segmentFrames),
            std::span<const RenderEvent>{moduleEvents_[module]}
                .first(moduleEventCount)});
        if (status != RenderStatus::ok) return status;
        if (!applyModuleMix(
                std::span<float>{moduleLeft_[module]}.first(segmentFrames),
                std::span<float>{moduleRight_[module]}.first(segmentFrames),
                delegatedRoute.globalModule, segment.startFrame,
                segment.endFrame))
          return RenderStatus::backendFailure;
      }
      for (std::size_t frame = 0U; frame < segmentFrames; ++frame) {
        const auto absolute = static_cast<std::size_t>(segment.startFrame) +
            frame;
        stagedLeft_[absolute] = moduleLeft_[0U][frame] +
            moduleLeft_[1U][frame];
        stagedRight_[absolute] = moduleRight_[0U][frame] +
            moduleRight_[1U][frame];
      }
      if (segment.resetAfter)
        for (auto& delegate : delegates_) delegate->reset();
    }
    if (!Vsc32RenderOutputTransaction::commit(
            std::span<const float>{stagedLeft_}.first(block.left.size()),
            std::span<const float>{stagedRight_}.first(block.right.size()),
            block.left, block.right))
      return RenderStatus::backendFailure;
    // Advance the bounded effect-transition protocol once per successfully
    // rendered block.  The recurrence buffers remain owned by the delegated
    // effect implementation; the ADEL cache only publishes its phase.
    projectionCache_.advanceEffectTransitions();
    projectionCache_.advanceTimeMs(
        resetGuardClock_.advanceFrames(
            static_cast<std::uint32_t>(block.left.size()) - resetGuardCursor));
    return RenderStatus::ok;
  }

  void reset() noexcept override {
    for (auto& delegate : delegates_)
      if (delegate != nullptr) delegate->reset();
    projectionCache_.reset();
    projectionConsumer_.reset();
    projectionTimeline_.reset();
    resetGuardClock_.reset();
    (void)resetGuardClock_.setSampleRate(performance_.sampleRate);
    voiceValueConsumer_.reset();
    voicePitchValueConsumer_.reset();
    voiceModulationValueConsumer_.reset();
    voiceToneModifyValueConsumer_.reset();
    voicePedalValueConsumer_.reset();
    voiceEffectValueConsumer_.reset();
    voiceSelectorValueConsumer_.reset();
    voiceCursorValueConsumer_.reset();
    voicePortamentoValueConsumer_.reset();
    voicePartValueConsumer_.reset();
    rendererEventValueConsumer_.reset();
    drumValueConsumer_.reset();
    sysexValueConsumer_.reset();
    sysexVoiceValueConsumer_.reset();
    sysexAudioDispatchConsumer_.reset();
    sysexPartProjectionConsumer_.reset();
    sysexDrumProjectionConsumer_.reset();
    voiceRequests_.fill({});
    voicePitchValueFrames_.fill({});
    voiceModulationValueFrames_.fill({});
    voiceToneModifyValueFrames_.fill({});
    voicePedalValueFrames_.fill({});
    voiceEffectValueFrames_.fill({});
    voiceSelectorValueFrames_.fill({});
    voiceCursorValueFrames_.fill({});
    voicePortamentoValueFrames_.fill({});
    voicePartValueFrames_.fill({});
    rendererEventValueFrames_.fill({});
    drumValueFrames_.fill({});
    sysexValueFrames_.fill({});
    sysexVoiceValueFrames_.fill({});
    sysexAudioDispatchFrames_.fill({});
    resetSegments_.fill({});
    filteredPrefix_.fill(0U);
    filteredModules_.fill(0U);
    filteredRouteMasks_.fill(0U);
    blockInitialGlobals_.fill({});
    for (auto& events : moduleEvents_) events.fill({});
    for (auto& buffer : moduleLeft_)
      std::fill(buffer.begin(), buffer.end(), 0.0F);
    for (auto& buffer : moduleRight_)
      std::fill(buffer.begin(), buffer.end(), 0.0F);
    resetSegmentCount_ = 0U;
  }

private:
  [[nodiscard]] bool applyModuleMix(
      const std::span<float> left, const std::span<float> right,
      const std::size_t module, const std::uint32_t segmentStart,
      const std::uint32_t segmentEnd) noexcept {
    return Vsc32GlobalTimelineMixConsumer::apply(
        left, right, module, segmentStart, segmentEnd,
        blockInitialGlobals_[module], projectionTimeline_);
  }

  std::array<std::unique_ptr<EngineInstance>, midiPortCount> delegates_{};
  std::uint32_t maximumBlockSize_{};
  Vsc32PerformanceSettings performance_{};
  Vsc32ResetGuardClock resetGuardClock_{};
  Vsc32RealtimeProjectionCache projectionCache_{};
  Vsc32RealtimeProjectionTimeline projectionTimeline_{};
  Vsc32RealtimeProjectionConsumer projectionConsumer_{};
  std::array<RenderEvent, Vsc32EventSchedulerContract::shortQueueCapacity>
      filteredEvents_{};
  std::array<std::uint8_t, Vsc32EventSchedulerContract::shortQueueCapacity>
      filteredModules_{};
  std::array<std::uint16_t, Vsc32EventSchedulerContract::shortQueueCapacity>
      filteredRouteMasks_{};
  static constexpr std::size_t moduleEventCapacity =
      Vsc32EventSchedulerContract::shortQueueCapacity * midiChannelCount;
  std::array<std::array<RenderEvent, moduleEventCapacity>,
             midiPortCount>
      moduleEvents_{};
  std::array<std::vector<float>, midiPortCount> moduleLeft_{};
  std::array<std::vector<float>, midiPortCount> moduleRight_{};
  std::vector<float> stagedLeft_{};
  std::vector<float> stagedRight_{};
  std::array<Vsc32GlobalControlFrame, midiPortCount> blockInitialGlobals_{};
  std::array<Vsc32ResetBoundarySegment, Vsc32ResetBoundaryPlanner::capacity>
      resetSegments_{};
  std::array<std::uint16_t, Vsc32ResetBoundaryPlanner::capacity>
      filteredPrefix_{};
  std::size_t resetSegmentCount_{};
  std::array<Vsc32VoiceRenderRequest, Vsc32VoiceRenderValueConsumer::capacity>
      voiceRequests_{};
  Vsc32VoiceRenderValueConsumer voiceValueConsumer_{};
  std::array<Vsc32VoicePitchValueFrame,
             Vsc32VoicePitchValueConsumer::capacity>
      voicePitchValueFrames_{};
  Vsc32VoicePitchValueConsumer voicePitchValueConsumer_{};
  std::array<Vsc32VoiceModulationValueFrame,
             Vsc32VoiceModulationValueConsumer::capacity>
      voiceModulationValueFrames_{};
  Vsc32VoiceModulationValueConsumer voiceModulationValueConsumer_{};
  std::array<Vsc32VoiceToneModifyValueFrame,
             Vsc32VoiceToneModifyValueConsumer::capacity>
      voiceToneModifyValueFrames_{};
  Vsc32VoiceToneModifyValueConsumer voiceToneModifyValueConsumer_{};
  std::array<Vsc32VoicePedalValueFrame,
             Vsc32VoicePedalValueConsumer::capacity>
      voicePedalValueFrames_{};
  Vsc32VoicePedalValueConsumer voicePedalValueConsumer_{};
  std::array<Vsc32VoiceEffectValueFrame,
             Vsc32VoiceEffectValueConsumer::capacity>
      voiceEffectValueFrames_{};
  Vsc32VoiceEffectValueConsumer voiceEffectValueConsumer_{};
  std::array<Vsc32VoiceSelectorValueFrame,
             Vsc32VoiceSelectorValueConsumer::capacity>
      voiceSelectorValueFrames_{};
  Vsc32VoiceSelectorValueConsumer voiceSelectorValueConsumer_{};
  std::array<Vsc32VoiceCursorValueFrame,
             Vsc32VoiceCursorValueConsumer::capacity>
      voiceCursorValueFrames_{};
  Vsc32VoiceCursorValueConsumer voiceCursorValueConsumer_{};
  std::array<Vsc32VoicePortamentoValueFrame,
             Vsc32VoicePortamentoValueConsumer::capacity>
      voicePortamentoValueFrames_{};
  Vsc32VoicePortamentoValueConsumer voicePortamentoValueConsumer_{};
  std::array<Vsc32VoicePartValueFrame,
             Vsc32VoicePartValueConsumer::capacity>
      voicePartValueFrames_{};
  Vsc32VoicePartValueConsumer voicePartValueConsumer_{};
  std::array<Vsc32RendererEventDescriptor,
             Vsc32RendererEventValueConsumer::capacity>
      rendererEventValueFrames_{};
  Vsc32RendererEventValueConsumer rendererEventValueConsumer_{};
  std::array<Vsc32DrumVoiceValueFrame, Vsc32DrumVoiceValueConsumer::capacity>
      drumValueFrames_{};
  Vsc32DrumVoiceValueConsumer drumValueConsumer_{};
  std::array<Vsc32SysExValueFrame, Vsc32SysExValueConsumer::capacity>
      sysexValueFrames_{};
  Vsc32SysExValueConsumer sysexValueConsumer_{};
  std::array<Vsc32SysExVoiceFrame,
             Vsc32SysExVoiceValueConsumer::capacity>
      sysexVoiceValueFrames_{};
  Vsc32SysExVoiceValueConsumer sysexVoiceValueConsumer_{};
  std::array<Vsc32SysExAudioDispatchFrame,
             Vsc32SysExAudioDispatchConsumer::capacity>
      sysexAudioDispatchFrames_{};
  Vsc32SysExAudioDispatchConsumer sysexAudioDispatchConsumer_{};
  Vsc32SysExPartProjectionConsumer sysexPartProjectionConsumer_{};
  Vsc32SysExDrumProjectionConsumer sysexDrumProjectionConsumer_{};
};

class Vsc32Backend final : public Backend {
public:
  Vsc32Backend() {
    descriptor_.id = "gehenna.roland.vsc32";
    descriptor_.displayName = "ROMnézia VSC 3.2 audible software backend";
    descriptor_.implementationVersion = "0.4.0-alpha.3";
    descriptor_.capabilities = {
      true, false, true, true, false, RealtimeClass::safe,
      {"gehenna.roland.gs-midi1",
       "gehenna.roland.vsc32.owner-waveset",
       "gehenna.roland.vsc32.s8-pcm-alpha",
       "gehenna.adel.api.v2",
       "gehenna.roland.vsc32.feature-contracts.v1",
       "gehenna.roland.vsc32.profile.sc55",
       "gehenna.roland.vsc32.profile.sc88",
       "gehenna.roland.vsc32.profile.sc88pro"}};
  }

  const BackendDescriptor& descriptor() const noexcept override { return descriptor_; }

  ProbeReport probe(const std::span<const RomImageView> images) const override {
    ProbeReport report;
    report.backendId = descriptor_.id;
    report.modelId = "roland.vsc32.v3.2.family";
    report.displayName = "Roland Virtual Sound Canvas 3.2";

    const auto profiles = vsc32Profiles();
    std::array<bool, 3U> found{};
    bool sawStructuralContainer = false;
    for (const auto& image : images) {
      if (image.role != RomRole::wave) continue;
      sawStructuralContainer =
          inspectVsc32Container(image.bytes).structurallyValid ||
          sawStructuralContainer;
      const auto* identified = identifyVsc32Container(image.bytes);
      if (identified == nullptr) continue;
      for (std::size_t index = 0U; index < profiles.size(); ++index) {
        if (&profiles[index] != identified || found[index]) continue;
        found[index] = true;
        report.recognized.push_back(fingerprint(image));
      }
    }

    bool complete = true;
    for (std::size_t index = 0U; index < profiles.size(); ++index) {
      if (found[index]) continue;
      complete = false;
      report.missing.push_back({
          RomRole::wave,
          std::string{profiles[index].sourceFile} +
              " exact VSC 3.2 owner WaveSet container"});
    }
    if (complete) report.confidence = MatchConfidence::exact;
    else if (sawStructuralContainer || !report.recognized.empty())
      report.confidence = MatchConfidence::structural;

    report.caveats.emplace_back(
      "The SC-55/SC-88/SC-88Pro labels identify VSC 3.2 software profiles, not the similarly named hardware models.");
    report.caveats.emplace_back(
      "The realtime melodic alpha uses VSC's de-transposed signed 8-bit PCM and the Ghidra-mapped cents pitch law; exact pitch-curve tables, modulation, interpolation, effects, drums, SysEx, and behavioral conformance remain open.");
    report.caveats.emplace_back(
      "Owner WaveSet containers are decoded only into the in-memory prepared model and must not be packaged or republished.");
    return report;
  }

  PreparationResult prepare(const std::span<const RomImageView> images) const override {
    PreparationResult result;
    result.probe = probe(images);
    if (vsc32Profiles().size() != 3U) {
      result.error = "The VSC profile registry does not match the prepared identity contract";
      return result;
    }
    if (!result.probe.complete() || result.probe.confidence != MatchConfidence::exact) {
      result.error = "The exact complete VSC 3.2 vsc55/vsc88/vsc88pro WaveSet is required";
      return result;
    }

    std::vector<Sc88PreparedDryWave> waves;
    std::vector<Sc88DryAlphaPatch> patches;
    std::vector<Vsc32SampleDescriptor> descriptors;
    std::uint8_t profileCoverageMask = 0U;
    for (const auto& profile : vsc32Profiles()) {
      const auto profileIndex = static_cast<std::size_t>(&profile - vsc32Profiles().data());
      const RomImageView* source{};
      for (const auto& image : images) {
        if (image.role == RomRole::wave &&
            identifyVsc32Container(image.bytes) == &profile) {
          source = &image;
          break;
        }
      }
      if (source == nullptr) {
        result.error = "A probed VSC profile disappeared during preparation";
        return result;
      }
      profileCoverageMask = static_cast<std::uint8_t>(
          profileCoverageMask | (std::uint8_t{1U} << profileIndex));
      auto decoded = decodeBank(source->bytes);
      if (!decoded) {
        result.error = decoded.error;
        return result;
      }
      const auto definition = std::span<const std::byte>{
          decoded.bytes.data(), static_cast<std::size_t>(profile.definitionBytes)};
      const auto pcm = std::span<const std::byte>{decoded.bytes}.subspan(
          decoded.pcmOffset);
      const auto geometry = expectedGeometry(profile.profile);
      if (countNamedRecords(
              definition, toneTableOffset, toneTableEnd, toneStride) != geometry.tones ||
          countNamedRecords(
              definition, multisampleTableOffset, multisampleTableEnd,
              multisampleStride) != geometry.multisamples ||
          countDescriptors(definition) != geometry.descriptors) {
        result.error = "The exact VSC definition table geometry drifted";
        return result;
      }
      const auto waveBase = waves.size();
      if (!prepareWaves(
              definition, pcm, geometry.descriptors, waves, descriptors,
              result.error) ||
          !preparePatches(
              definition, geometry, waveBase, patches, result.error))
        return result;
    }
    std::sort(patches.begin(), patches.end(), [](const auto& left, const auto& right) {
      return std::tuple{left.toneMap, left.bankMsb, left.program} <
             std::tuple{right.toneMap, right.bankMsb, right.program};
    });
    Vsc32PreparedModelContract preparedModel;
    preparedModel.profileCount = static_cast<std::uint16_t>(vsc32Profiles().size());
    preparedModel.fingerprintCount = static_cast<std::uint16_t>(
        result.probe.recognized.size());
    preparedModel.profileCoverageMask = profileCoverageMask;
    for (std::size_t index = 0U; index < vsc32Profiles().size(); ++index)
      preparedModel.profileIdentityOrder[index] = static_cast<std::uint8_t>(
          vsc32Profiles()[index].profile);
    preparedModel.waveformCount = static_cast<std::uint32_t>(waves.size());
    preparedModel.descriptorCount = static_cast<std::uint32_t>(descriptors.size());
    preparedModel.catalogEntryCount = static_cast<std::uint32_t>(patches.size());
    preparedModel.catalogIdentityBound = validateCatalogIdentity(patches);
    preparedModel.completeProfileSet = result.probe.complete();
    if (!preparedModel.valid()) {
      result.error = "Prepared VSC model receipt is invalid";
      return result;
    }
    result.model = std::make_unique<Vsc32Model>(
        descriptor_, result.probe.recognized,
        std::move(waves), std::move(patches), std::move(descriptors),
        preparedModel);
    return result;
  }

  InstanceResult createInstance(
      const PreparedModel& model,
      const double sampleRate,
      const std::uint32_t maximumBlockSize) const override {
    const auto* vsc = dynamic_cast<const Vsc32Model*>(&model);
    if (vsc == nullptr || model.backend().id != descriptor_.id)
      return {nullptr, "Prepared model does not belong to the VSC 3.2 backend"};
    if (!vsc->preparedModel().valid() || !vsc->featureContract().valid())
      return {nullptr, "Prepared VSC32 feature contract is invalid"};
    const auto supportedRate =
        [](const double rate) noexcept {
          return std::isfinite(rate) &&
              (std::abs(rate - 11'025.0) < 0.01 ||
               std::abs(rate - 22'050.0) < 0.01 ||
               std::abs(rate - 44'100.0) < 0.01);
        };
    if (!supportedRate(sampleRate) || maximumBlockSize == 0U)
      return {nullptr,
              "VSC 3.2 requires 11.025, 22.05, or 44.1 kHz and a non-zero block size"};
    auto performance = vsc32FeatureContractDefaults.performance;
    performance.sampleRate = static_cast<Vsc32SampleRate>(
        static_cast<std::uint32_t>(sampleRate));
    try {
      std::array<std::unique_ptr<EngineInstance>, midiPortCount> delegates{};
      for (auto& delegate : delegates)
        delegate = std::make_unique<Sc88DryAlphaEngine>(
            vsc->waves(), vsc->patches(), vsc->interpolationKernel(),
            sampleRate, maximumBlockSize);
      return {std::make_unique<Vsc32EngineAdapter>(
                  std::move(delegates), maximumBlockSize, performance), {}};
    } catch (const std::exception& error) {
      return {nullptr, std::string{"VSC 3.2 instance allocation failed: "} +
                          error.what()};
    } catch (...) {
      return {nullptr, "VSC 3.2 instance allocation failed"};
    }
  }

private:
  BackendDescriptor descriptor_;
};

} // namespace

std::unique_ptr<Backend> createVsc32Backend() {
  return std::make_unique<Vsc32Backend>();
}

} // namespace gehenna::adel::backends
