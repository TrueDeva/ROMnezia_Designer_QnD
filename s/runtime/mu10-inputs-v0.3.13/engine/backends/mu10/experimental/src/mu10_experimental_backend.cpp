#include "mu10_experimental_backend.h"

#include "mu10_experimental_dpcm.h"
#include "mu10_experimental_envelope.h"
#include "mu10_experimental_filter.h"
#include "mu10_experimental_lfo.h"
#include "mu10_experimental_pan.h"
#include "mu10_experimental_pitch.h"
#include "mu10_word_conversion.h"

#include "gehenna/adel/native_rom.h"
#include "gehenna/adel/yamaha_mu10_transform.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace romnezia::mu10::experimental {
namespace {

using namespace gehenna::adel;

constexpr std::string_view kModelId = "yamaha.mu10.v0.05.experimental.qnd-piano-oboe-cc1-v0.3.15";
constexpr std::uint8_t kProgram = 0U;
constexpr std::uint8_t kRootKey = 60U;
constexpr std::int32_t kRootAccumulatorWord = -1059;
constexpr std::int32_t kAccumulatorPerKey = 100;
// MU-10's 32-note limit is supported by the one-part Oboe path. The full-pool
// replacement rule below remains a QnD age-steal approximation; firmware
// selector identity is not yet resolved.
constexpr std::uint32_t kVoiceCount = 32U;
constexpr double kReferenceClock = 44100.0;
constexpr float kMasterGain = 0.12F;
// Default PAN byte observed for an isolated one-part Oboe note in the pinned
// MAME software reference. This is not asserted as a universal/native default.
constexpr std::uint8_t kObservedOboePanByte = 0x22U;
constexpr std::string_view kVelocityProfile = "h1-single-session-quadratic-candidate";
constexpr double kEmpiricalReleaseTimeConstantSeconds = 0.10;
constexpr double kKey72ReleaseTailStartSeconds = 0.28;
constexpr double kKey72ReleaseTailTimeConstantSeconds = 0.21;
constexpr std::uint8_t kReleaseReferenceSpeedByte = 0x3cU;
constexpr float kReleaseSilenceFloor = 0.00001F;
constexpr std::uint16_t kInvalidZoneIndex = UINT16_MAX;

// Fresh-reset, provider-disabled MAME captures of the settled recurring SWP00
// pitch write, one exact word per program-68 key 12-107. Comparator steps are
// retained as a consistency column; these are software-reference, not silicon laws.
constexpr std::array<std::uint16_t, 96> kOboePitchWords{
    0xB797U, 0xC405U, 0xC443U, 0xC483U, 0xC4C8U, 0xC511U, 0xC55EU,
    0xC5B0U, 0xC606U, 0xC662U, 0xC6C3U, 0xC72AU, 0xC797U, 0xD405U,
    0xD443U, 0xD483U, 0xD4C8U, 0xD511U, 0xD55EU, 0xD5B0U, 0xD606U,
    0xD662U, 0xD6C3U, 0xD72AU, 0xD797U, 0xE405U, 0xE443U, 0xE483U,
    0xE4C8U, 0xE511U, 0xE55EU, 0xE5B0U, 0xE606U, 0xE662U, 0xE6C3U,
    0xE72AU, 0xE797U, 0xF405U, 0xF443U, 0xF483U, 0xF4C8U, 0xF511U,
    0xF55EU, 0xF5B0U, 0xF606U, 0xF662U, 0xF6C3U, 0xF72AU, 0xF797U,
    0x405U, 0xF5F8U, 0xF653U, 0xF6B3U, 0xF719U, 0xF785U, 0xF7F8U,
    0x439U, 0x479U, 0xF6C3U, 0xF72AU, 0xF797U, 0x405U, 0x443U,
    0x483U, 0xF6B3U, 0xF719U, 0xF785U, 0xF7F8U, 0x439U, 0x479U,
    0x4BDU, 0x505U, 0x551U, 0x5A2U, 0x5F8U, 0x2483U, 0x24C8U,
    0x2511U, 0x255EU, 0x25B0U, 0x2606U, 0x2662U, 0x26C3U, 0x272AU,
    0x2797U, 0x3405U, 0x26CFU, 0x2737U, 0x27A5U, 0x340CU, 0x344AU,
    0x348BU, 0x34D1U, 0x351AU, 0x3568U, 0x35BAU,};
constexpr std::array<std::uint32_t, 96> kOboeMameStepsQ15{
    0x3CBU, 0x405U, 0x443U, 0x483U, 0x4C8U, 0x511U, 0x55EU,
    0x5B0U, 0x606U, 0x662U, 0x6C3U, 0x72AU, 0x797U, 0x80AU,
    0x886U, 0x906U, 0x990U, 0xA22U, 0xABCU, 0xB60U, 0xC0CU,
    0xCC4U, 0xD86U, 0xE54U, 0xF2EU, 0x1014U, 0x110CU, 0x120CU,
    0x1320U, 0x1444U, 0x1578U, 0x16C0U, 0x1818U, 0x1988U, 0x1B0CU,
    0x1CA8U, 0x1E5CU, 0x2028U, 0x2218U, 0x2418U, 0x2640U, 0x2888U,
    0x2AF0U, 0x2D80U, 0x3030U, 0x3310U, 0x3618U, 0x3950U, 0x3CB8U,
    0x4050U, 0x2FC0U, 0x3298U, 0x3598U, 0x38C8U, 0x3C28U, 0x3FC0U,
    0x4390U, 0x4790U, 0x3618U, 0x3950U, 0x3CB8U, 0x4050U, 0x4430U,
    0x4830U, 0x3598U, 0x38C8U, 0x3C28U, 0x3FC0U, 0x4390U, 0x4790U,
    0x4BD0U, 0x5050U, 0x5510U, 0x5A20U, 0x5F80U, 0x120C0U, 0x13200U,
    0x14440U, 0x15780U, 0x16C00U, 0x18180U, 0x19880U, 0x1B0C0U, 0x1CA80U,
    0x1E5C0U, 0x20280U, 0x1B3C0U, 0x1CDC0U, 0x1E940U, 0x20600U, 0x22500U,
    0x24580U, 0x26880U, 0x28D00U, 0x2B400U, 0x2DD00U,};
// Difference from the key-68 Oboe Q/K curve. Five-velocity grid coverage
// exists for every key; full 1..127 sweeps cover each distinct offset and the
// neighboring row/boundary anchors. All are MAME software-reference evidence.
constexpr std::array<std::int16_t, 96> kOboeQkOffsets{
    -160, -160, -160, -160, -160, -160, -160, -160,
    -160, -160, -160, -160, -160, -160, -160, -160,
    -160, -160, -160, -160, -160, -160, -160, -160,
    -160, -160, -160, -160, -160, -160, -160, -160, -160, -160,
    -160, -160, -160, -160, -128, -96, -96, -64, -32, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    -32, 8086, 8086, 8086, 8086, 8086, 8086, 8086, 8086, 8086,
    8086, 8086, 8086, 8086, 8086, 8086, 8086, 8086, 8086, 8086, 8086, 8086};

struct ChannelState {
  std::uint8_t program{};
  std::uint8_t volume{127U};
  std::uint8_t expression{127U};
  std::uint8_t pan{64U};
  std::uint8_t modulation{};
  bool modulationReceived{};
  std::uint16_t bend{8192U};
  bool sustain{};
};

struct Voice {
  bool active{};
  bool keyDown{};
  bool heldBySustain{};
  std::uint8_t channel{};
  std::uint8_t lfoSlot{};
  std::uint8_t key{};
  std::uint8_t velocity{};
  std::uint8_t softwareReferenceOboeGloByte{};
  std::uint8_t softwareReferenceOboePanByte{};
  std::uint16_t softwareReferenceOboePanLeftAttenuation{};
  std::uint16_t softwareReferenceOboePanRightAttenuation{};
  std::uint8_t softwareReferenceOboeNoteOffDecaySpeedByte{};
  std::uint8_t softwareReferenceOboeNoteOffDecayLevelByte{};
  std::uint16_t zoneIndex{kInvalidZoneIndex};
  std::uint64_t age{};
  std::uint64_t phaseQ32{};
  std::uint64_t stepQ32{};
  float releaseGain{1.0F};
  float releaseCoefficient{};
  float releaseTailCoefficient{};
  std::uint64_t releaseTailStartFrames{};
  std::uint64_t releaseElapsedFrames{};
  bool looped{};
  bool hasSoftwareReferenceOboeEnvelope{};
  bool oboeEnvelopeRetireAfterFrame{};
  mu10_experimental_envelope_state oboeEnvelope{};
  std::uint16_t oboeEnvelopeOutputLevel{};
  mu10_experimental_filter_state filter{};
};

void silence(RenderBlock block) noexcept {
  std::fill(block.left.begin(), block.left.end(), 0.0F);
  std::fill(block.right.begin(), block.right.end(), 0.0F);
}

float velocityAmplitude(const std::uint8_t velocity) noexcept {
  const float normalized = static_cast<float>(velocity) / 127.0F;
  return normalized * normalized;
}

std::uint8_t mameDecayStepCountPer128Samples(const std::uint8_t speed) noexcept {
  // Exact bounded average for the three firmware bytes observed in this lane,
  // derived from the pinned MAME interpolation_step schedule.
  switch (speed) {
  case 0x38U: return 8U;
  case 0x3cU: return 12U;
  case 0x3eU: return 14U;
  default: return 0U;
  }
}

std::size_t releaseSpeedIndex(const std::uint8_t speed) noexcept {
  switch (speed) {
  case 0x38U: return 0U;
  case 0x3cU: return 1U;
  case 0x3eU: return 2U;
  default: return 3U;
  }
}

float releaseCoefficientFor(const std::uint8_t speed,
                            const double sampleRate) noexcept {
  const auto rate = mameDecayStepCountPer128Samples(speed);
  const auto referenceRate =
      mameDecayStepCountPer128Samples(kReleaseReferenceSpeedByte);
  if (rate == 0U || referenceRate == 0U) return 0.0F;
  const double timeConstant = kEmpiricalReleaseTimeConstantSeconds *
                              static_cast<double>(referenceRate) /
                              static_cast<double>(rate);
  return static_cast<float>(std::exp(-1.0 / (timeConstant * sampleRate)));
}

bool validPianoAsset(const PianoPcmAsset& asset) noexcept {
  if (asset.zones.empty() || asset.zones.size() >= kInvalidZoneIndex) return false;
  std::array<std::array<bool, 128>, 128> assigned{};
  for (const auto& zone : asset.zones) {
    if (zone.program > 127U || zone.samples.size() < 2U ||
        zone.firstKey > zone.lastKey ||
        static_cast<std::size_t>(zone.lastKey - zone.firstKey) + 1U >
            zone.pitchStepsQ15.size() ||
        (!zone.softwareReferenceOboeQkOffsetsByKey.empty() &&
         zone.softwareReferenceOboeQkOffsetsByKey.size() !=
             static_cast<std::size_t>(zone.lastKey - zone.firstKey) + 1U) ||
        (zone.applySoftwareReferenceOboeEnvelope &&
         (zone.softwareReferenceOboeGloOffsetsByKey.size() !=
              static_cast<std::size_t>(zone.lastKey - zone.firstKey) + 1U ||
          zone.softwareReferenceOboeAttackSpeedByte == 0U ||
          zone.softwareReferenceOboeDecaySpeedByte == 0U ||
          (zone.softwareReferenceOboeNoteOffDecaySpeedByte != 0xCCU &&
           zone.softwareReferenceOboeNoteOffDecaySpeedByte != 0xD0U))) ||
        (!zone.applySoftwareReferenceOboeEnvelope &&
         !zone.softwareReferenceOboeGloOffsetsByKey.empty()) ||
        (!zone.applySoftwareReferenceOboeEnvelope &&
         mameDecayStepCountPer128Samples(
             zone.softwareReferenceDecaySpeedByte) == 0U) ||
        zone.loopStart >= zone.loopEnd || zone.loopEnd > zone.samples.size() ||
        zone.softwareReferenceLoopAdjustmentQ15 > 0x7e00U ||
        (!zone.steadyLoopSamples.empty() &&
         (zone.steadyLoopSamples.size() != zone.loopEnd - zone.loopStart ||
          zone.loopEnd >= zone.samples.size())))
      return false;
    for (std::size_t key = zone.firstKey; key <= zone.lastKey; ++key) {
      const auto stepIndex = key - zone.firstKey;
      if (assigned[zone.program][key] || zone.pitchStepsQ15[stepIndex] == 0U) return false;
      assigned[zone.program][key] = true;
    }
  }
  return true;
}

bool decodeMame12Sample(const std::uint8_t* wave, const std::size_t waveSize,
                        const std::uint32_t address, const std::int64_t position,
                        std::int16_t& output) noexcept {
  std::int64_t quarter = position / 4;
  std::int64_t phase = position % 4;
  if (phase < 0) {
    --quarter;
    phase += 4;
  }
  const auto byteAddress = static_cast<std::int64_t>(address) + quarter * 6;
  const auto readWord = [wave, waveSize, byteAddress](const std::int64_t relative,
                                                       std::uint16_t& value) {
    const auto offset = byteAddress + relative;
    if (offset < 0 || static_cast<std::uint64_t>(offset) + 1U >= waveSize)
      return false;
    value = static_cast<std::uint16_t>(wave[offset]) |
            (static_cast<std::uint16_t>(wave[offset + 1]) << 8U);
    return true;
  };
  std::uint16_t w0{}, w1{}, w2{};
  std::uint16_t sample{};
  switch (phase) {
  case 0:
    if (!readWord(0, w0)) return false;
    sample = static_cast<std::uint16_t>(w0 << 4U);
    break;
  case 1:
    if (!readWord(0, w0) || !readWord(2, w1)) return false;
    sample = static_cast<std::uint16_t>(((w0 >> 8U) | (w1 << 8U)) & 0xfff0U);
    break;
  case 2:
    if (!readWord(2, w1) || !readWord(4, w2)) return false;
    sample = static_cast<std::uint16_t>(((w1 >> 4U) & 0x0ff0U) | (w2 << 12U));
    break;
  case 3:
    if (!readWord(4, w2)) return false;
    sample = static_cast<std::uint16_t>(w2 & 0xfff0U);
    break;
  default:
    return false;
  }
  output = std::bit_cast<std::int16_t>(sample);
  return true;
}

class PianoInstance final : public EngineInstance {
public:
  PianoInstance(std::shared_ptr<const PianoPcmAsset> asset,
                const double sampleRate, const std::uint32_t maximumBlockSize)
      : asset_(std::move(asset)), sampleRate_(sampleRate),
        maximumBlockSize_(maximumBlockSize) {
    for (auto& programZones : zoneIndexByProgramKey_)
      programZones.fill(kInvalidZoneIndex);
    zonePitchStepsQ32_.resize(asset_->zones.size());
    for (std::size_t zoneIndex = 0U; zoneIndex < asset_->zones.size(); ++zoneIndex) {
      const auto& zone = asset_->zones[zoneIndex];
      auto& zoneSteps = zonePitchStepsQ32_[zoneIndex];
      zoneSteps.resize(zone.pitchStepsQ15.size());
      const double hostScale = kReferenceClock / sampleRate_;
      for (std::size_t offset = 0U; offset < zone.pitchStepsQ15.size(); ++offset) {
        const auto pitchQ32 = std::uint64_t{zone.pitchStepsQ15[offset]} << 17U;
        const double scaled = static_cast<double>(pitchQ32) * hostScale;
        zoneSteps[offset] = static_cast<std::uint64_t>(std::clamp(
            scaled, 1.0, static_cast<double>(std::numeric_limits<std::uint64_t>::max())));
      }
      for (std::size_t key = zone.firstKey; key <= zone.lastKey; ++key) {
        zoneIndexByProgramKey_[zone.program][key] = static_cast<std::uint16_t>(zoneIndex);
      }
    }
    for (std::size_t bend = 0; bend < bendRatios_.size(); ++bend) {
      const double normalized =
          (static_cast<double>(bend) - 8192.0) / 8192.0;
      bendRatios_[bend] = std::exp2(normalized / 6.0); // +/- two semitones.
    }
    releaseCoefficients_[0] = releaseCoefficientFor(0x38U, sampleRate_);
    releaseCoefficients_[1] = releaseCoefficientFor(0x3cU, sampleRate_);
    releaseCoefficients_[2] = releaseCoefficientFor(0x3eU, sampleRate_);
    key72ReleaseTailStartFrames_ = static_cast<std::uint64_t>(std::llround(
        kKey72ReleaseTailStartSeconds * sampleRate_));
    key72ReleaseTailCoefficient_ = static_cast<float>(std::exp(
        -1.0 / (kKey72ReleaseTailTimeConstantSeconds * sampleRate_)));
  }

  RenderStatus render(RenderBlock block) noexcept override {
    if (!validBuffer(block)) {
      silence(block);
      return RenderStatus::invalidBuffer;
    }
    for (const auto& event : block.events) {
      if (event.type != EventType::midi1 || event.midiSize == 0U ||
          event.midiSize > event.midi.size() ||
          (!block.left.empty() && event.sampleOffset >= block.left.size()) ||
          block.left.empty() || !validMidi(event)) {
        silence(block);
        return RenderStatus::unsupportedEvent;
      }
    }
    std::uint32_t priorOffset = 0U;
    bool firstEvent = true;
    for (const auto& event : block.events) {
      if (!firstEvent && event.sampleOffset < priorOffset) {
        silence(block);
        return RenderStatus::eventOrderViolation;
      }
      priorOffset = event.sampleOffset;
      firstEvent = false;
    }

    std::size_t eventIndex = 0U;
    for (std::size_t frame = 0; frame < block.left.size(); ++frame) {
      while (eventIndex < block.events.size() &&
             block.events[eventIndex].sampleOffset == frame) {
        applyMidi(block.events[eventIndex]);
        ++eventIndex;
      }
      advanceOboeEnvelopeClock();
      float left = 0.0F;
      float right = 0.0F;
      for (auto& voice : voices_) {
        if (!voice.active) continue;
        const auto& zone = asset_->zones[voice.zoneIndex];
        const std::uint64_t sampleIndex64 = voice.phaseQ32 >> 32U;
        std::uint64_t wrappedIndex = sampleIndex64;
        const auto loopStart = static_cast<std::uint64_t>(zone.loopStart);
        const auto loopEnd = static_cast<std::uint64_t>(zone.loopEnd);
        const auto loopLength = loopEnd - loopStart;
        const bool hasSteadyLoop =
            zone.steadyLoopSamples.size() == loopLength;
        if (wrappedIndex >= loopEnd) {
          const std::uint64_t loopPeriodQ32 = loopLength << 32U;
          const std::uint64_t loopStartQ32 = loopStart << 32U;
          const std::uint64_t phaseWithinLoop =
              (voice.phaseQ32 - loopStartQ32) % loopPeriodQ32;
          const std::uint64_t adjustmentQ32 =
              static_cast<std::uint64_t>(zone.softwareReferenceLoopAdjustmentQ15)
              << 17U;
          voice.phaseQ32 = loopStartQ32 +
              ((phaseWithinLoop + adjustmentQ32) % loopPeriodQ32);
          wrappedIndex = voice.phaseQ32 >> 32U;
          voice.looped = true;
        }
        const auto nextIndex = wrappedIndex + 1U < loopEnd
                                   ? wrappedIndex + 1U
                               : !voice.looped && wrappedIndex + 1U < zone.samples.size()
                                   ? wrappedIndex + 1U
                                   : loopStart;
        const auto fraction = static_cast<std::uint32_t>(voice.phaseQ32);
        const float blend = static_cast<float>(fraction) / 4294967296.0F;
        const auto sampleAt = [&](const std::uint64_t index) {
          if (voice.looped && hasSteadyLoop && index >= loopStart &&
              index < loopEnd)
            return static_cast<float>(
                zone.steadyLoopSamples[static_cast<std::size_t>(index - loopStart)]);
          return static_cast<float>(zone.samples[index]);
        };
        const float first = sampleAt(wrappedIndex);
        const float second = sampleAt(nextIndex);
        const float interpolated = first + (second - first) * blend;
        const auto filterInput = static_cast<std::int16_t>(std::clamp(
            std::lround(interpolated), -32768L, 32767L));
        const std::int32_t filtered16_6 = zone.applySoftwareReferenceFilter
            ? mu10_experimental_filter_step(&voice.filter, filterInput)
            : static_cast<std::int32_t>(filterInput) * 64;
        float decodedLeft;
        float decodedRight;
        if (voice.hasSoftwareReferenceOboeEnvelope) {
          const std::int32_t baseAttenuation =
              static_cast<std::int32_t>(voice.oboeEnvelopeOutputLevel) +
              (static_cast<std::int32_t>(voice.softwareReferenceOboeGloByte) << 4) +
              (static_cast<std::int32_t>(zone.softwareReferenceOboeDrySendByte) << 4);
          const auto mixedLeft16_6 = mu10_experimental_volume_apply(
              baseAttenuation + voice.softwareReferenceOboePanLeftAttenuation,
              filtered16_6);
          const auto mixedRight16_6 = mu10_experimental_volume_apply(
              baseAttenuation + voice.softwareReferenceOboePanRightAttenuation,
              filtered16_6);
          decodedLeft = static_cast<float>(mixedLeft16_6) / (32768.0F * 64.0F);
          decodedRight = static_cast<float>(mixedRight16_6) / (32768.0F * 64.0F);
        } else {
          decodedLeft = static_cast<float>(filtered16_6) / (32768.0F * 64.0F);
          decodedRight = decodedLeft;
        }
        const auto& channel = channels_[voice.channel];
        const float velocityGain = voice.hasSoftwareReferenceOboeEnvelope
                                       ? 1.0F : velocityAmplitude(voice.velocity);
        const float controls = velocityGain *
                               (static_cast<float>(channel.volume) / 127.0F) *
                               (static_cast<float>(channel.expression) / 127.0F) *
                               voice.releaseGain * kMasterGain;
        const float pan = static_cast<float>(channel.pan);
        const float leftPan = pan <= 64.0F ? 1.0F : 1.0F - (pan - 64.0F) / 63.0F;
        const float rightPan = pan >= 64.0F ? 1.0F : pan / 64.0F;
        left += decodedLeft * controls * leftPan;
        right += decodedRight * controls * rightPan;

        const auto& lfo = lfos_[voice.lfoSlot];
        const auto modulationQ32 = static_cast<std::int64_t>(
            lfo.latest_pitch_modulation) * (std::int64_t{1} << 21U);
        const auto scaledModulation = static_cast<std::int64_t>(std::llround(
            static_cast<double>(modulationQ32) * kReferenceClock / sampleRate_));
        const auto combinedStep = std::max<std::int64_t>(
            static_cast<std::int64_t>(voice.stepQ32) + scaledModulation, 1);
        voice.phaseQ32 += static_cast<std::uint64_t>(combinedStep);
        if (!voice.hasSoftwareReferenceOboeEnvelope &&
            !voice.keyDown && !voice.heldBySustain) {
          const bool inKey72Tail = voice.key == 72U &&
              voice.releaseElapsedFrames > voice.releaseTailStartFrames;
          voice.releaseGain *= inKey72Tail ? voice.releaseTailCoefficient
                                           : voice.releaseCoefficient;
          ++voice.releaseElapsedFrames;
          if (voice.releaseGain <= kReleaseSilenceFloor) {
            voice.releaseGain = 0.0F;
            voice.active = false;
          }
        }
      }
      for (auto& voice : voices_) {
        if (voice.oboeEnvelopeRetireAfterFrame) {
          voice.oboeEnvelopeRetireAfterFrame = false;
          voice.active = false;
        }
      }
      block.left[frame] = left;
      block.right[frame] = right;
    }
    return RenderStatus::ok;
  }

  void reset() noexcept override {
    voices_.fill({});
    channels_.fill({});
    for (auto& lfo : lfos_) mu10_experimental_lfo_reset(&lfo);
    for (auto& channel : channels_) {
      channel.volume = 127U;
      channel.expression = 127U;
      channel.pan = 64U;
      channel.bend = 8192U;
    }
    age_ = 0U;
    oboeEnvelopeClockPhase_ = 0.0;
    oboeSampleCounter_ = 0U;
  }

private:
  void advanceOboeEnvelopeClock() noexcept {
    oboeEnvelopeClockPhase_ += kReferenceClock;
    while (oboeEnvelopeClockPhase_ >= sampleRate_) {
      for (auto& lfo : lfos_) mu10_experimental_lfo_step(&lfo);
      for (auto& voice : voices_) {
        if (!voice.active || !voice.hasSoftwareReferenceOboeEnvelope) continue;
        if (voice.oboeEnvelopeRetireAfterFrame) continue;
        if (!mu10_experimental_envelope_active(&voice.oboeEnvelope)) {
          voice.active = false;
          continue;
        }
        voice.oboeEnvelopeOutputLevel = mu10_experimental_envelope_step(
            &voice.oboeEnvelope, oboeSampleCounter_);
        if (!mu10_experimental_envelope_active(&voice.oboeEnvelope))
          voice.oboeEnvelopeRetireAfterFrame = true;
      }
      ++oboeSampleCounter_;
      oboeEnvelopeClockPhase_ -= sampleRate_;
    }
  }

  bool validBuffer(const RenderBlock& block) const noexcept {
    if (!asset_ || !validPianoAsset(*asset_) ||
        block.left.size() != block.right.size() ||
        block.left.size() > maximumBlockSize_)
      return false;
    return true;
  }

  static bool validMidi(const RenderEvent& event) noexcept {
    const auto status = event.midi[0];
    if (status == 0xffU) return event.midiSize == 1U;
    if (status < 0x80U) return false;
    const auto kind = static_cast<std::uint8_t>(status & 0xf0U);
    const bool twoByte = kind == 0xc0U || kind == 0xd0U;
    if ((twoByte && event.midiSize != 2U) || (!twoByte && event.midiSize != 3U))
      return false;
    const auto dataCount = twoByte ? 1U : 2U;
    for (std::size_t index = 1U; index <= dataCount; ++index) {
      if (event.midi[index] > 127U) return false;
    }
    return true;
  }

  std::uint64_t pitchStep(const std::uint8_t key, const std::uint16_t zoneIndex,
                          const std::uint16_t bend) const noexcept {
    const auto& zone = asset_->zones[zoneIndex];
    const auto stepIndex = static_cast<std::size_t>(key - zone.firstKey);
    const double adjusted = static_cast<double>(zonePitchStepsQ32_[zoneIndex][stepIndex]) *
                            bendRatios_[bend];
    return static_cast<std::uint64_t>(std::clamp(
        adjusted, 1.0, static_cast<double>(std::numeric_limits<std::uint64_t>::max())));
  }

  void releaseVoice(Voice& voice) noexcept {
    if (!voice.keyDown && !voice.heldBySustain) return;
    if (channels_[voice.channel].sustain) {
      voice.keyDown = false;
      voice.heldBySustain = true;
    } else {
      beginRelease(voice);
    }
  }

  static void beginRelease(Voice& voice) noexcept {
    voice.keyDown = false;
    voice.heldBySustain = false;
    voice.releaseElapsedFrames = 0U;
    if (voice.hasSoftwareReferenceOboeEnvelope) {
      mu10_experimental_envelope_note_off(
          &voice.oboeEnvelope,
          voice.softwareReferenceOboeNoteOffDecaySpeedByte,
          voice.softwareReferenceOboeNoteOffDecayLevelByte);
    }
  }

  void noteOn(const std::uint8_t channel, const std::uint8_t key,
              const std::uint8_t velocity) noexcept {
    if (velocity == 0U) {
      noteOff(channel, key);
      return;
    }
    const auto zoneIndex = zoneIndexByProgramKey_[channels_[channel].program][key];
    if (zoneIndex == kInvalidZoneIndex)
      return;
    Voice* selected = nullptr;
    for (auto& voice : voices_) {
      if (!voice.active) {
        selected = &voice;
        break;
      }
    }
    if (selected == nullptr) {
      selected = &*std::min_element(voices_.begin(), voices_.end(),
          [](const Voice& lhs, const Voice& rhs) { return lhs.age < rhs.age; });
    }
    const auto& zone = asset_->zones[zoneIndex];
    const auto speedIndex = releaseSpeedIndex(zone.softwareReferenceDecaySpeedByte);
    if (!zone.applySoftwareReferenceOboeEnvelope &&
        speedIndex >= releaseCoefficients_.size()) return;
    Voice newVoice{};
    newVoice.active = true;
    newVoice.keyDown = true;
    newVoice.channel = channel;
    newVoice.key = key;
    newVoice.velocity = velocity;
    newVoice.zoneIndex = zoneIndex;
    newVoice.age = ++age_;
    newVoice.stepQ32 = pitchStep(key, zoneIndex, channels_[channel].bend);
    newVoice.releaseGain = 1.0F;
    newVoice.releaseCoefficient = speedIndex < releaseCoefficients_.size()
                                      ? releaseCoefficients_[speedIndex] : 0.0F;
    newVoice.hasSoftwareReferenceOboeEnvelope =
        zone.applySoftwareReferenceOboeEnvelope;
    if (newVoice.hasSoftwareReferenceOboeEnvelope) {
      const auto slot = static_cast<std::size_t>(selected - voices_.data());
      newVoice.lfoSlot = static_cast<std::uint8_t>(slot);
      newVoice.softwareReferenceOboePanByte = kObservedOboePanByte;
      if (mu10_experimental_pan_attenuation(
              newVoice.softwareReferenceOboePanByte,
              &newVoice.softwareReferenceOboePanLeftAttenuation,
              &newVoice.softwareReferenceOboePanRightAttenuation) !=
          MU10_EXPERIMENTAL_PAN_OK) {
        return;
      }
      const auto& oboeZone = zone;
      const auto keyIndex = static_cast<std::size_t>(key - oboeZone.firstKey);
      if (mu10_experimental_oboe_glo(
              velocity, oboeZone.softwareReferenceOboeGloOffsetsByKey[keyIndex],
              &newVoice.softwareReferenceOboeGloByte) !=
              MU10_EXPERIMENTAL_ENVELOPE_OK ||
          mu10_experimental_envelope_init(
              &newVoice.oboeEnvelope,
              oboeZone.softwareReferenceOboeAttackSpeedByte,
              oboeZone.softwareReferenceOboeAttackLevelByte,
              oboeZone.softwareReferenceOboeDecaySpeedByte,
              oboeZone.softwareReferenceOboeDecayLevelByte) !=
              MU10_EXPERIMENTAL_ENVELOPE_OK) {
        return;
      }
      newVoice.oboeEnvelopeOutputLevel = newVoice.oboeEnvelope.level;
      newVoice.softwareReferenceOboeNoteOffDecaySpeedByte =
          oboeZone.softwareReferenceOboeNoteOffDecaySpeedByte;
      newVoice.softwareReferenceOboeNoteOffDecayLevelByte =
          oboeZone.softwareReferenceOboeNoteOffDecayLevelByte;
    }
    if (key == 72U && asset_->zones[zoneIndex].program == kProgram) {
      newVoice.releaseTailCoefficient = key72ReleaseTailCoefficient_;
      newVoice.releaseTailStartFrames = key72ReleaseTailStartFrames_;
    }
    const auto filterStatus = zone.softwareReferenceOboeQkOffsetsByKey.empty()
        ? mu10_experimental_filter_init(&newVoice.filter, velocity)
        : mu10_experimental_filter_init_oboe(
              &newVoice.filter, velocity,
              zone.softwareReferenceOboeQkOffsetsByKey[
                  static_cast<std::size_t>(key - zone.firstKey)]);
    if (filterStatus != MU10_EXPERIMENTAL_FILTER_OK)
      return;
    if (newVoice.hasSoftwareReferenceOboeEnvelope) {
      auto& lfo = lfos_[newVoice.lfoSlot];
      mu10_experimental_lfo_configure(
          &lfo, 0x6fU,
          channels_[channel].modulationReceived
              ? mu10_experimental_oboe_pitch_depth(
                    channels_[channel].modulation)
              : 0U);
    }
    *selected = newVoice;
  }

  void noteOff(const std::uint8_t channel, const std::uint8_t key) noexcept {
    for (auto& voice : voices_) {
      if (voice.active && voice.channel == channel && voice.key == key && voice.keyDown)
        releaseVoice(voice);
    }
  }

  void allNotesOff(const std::uint8_t channel, const bool immediate) noexcept {
    for (auto& voice : voices_) {
      if (voice.active && voice.channel == channel) {
        if (immediate) voice.active = false;
        else releaseVoice(voice);
      }
    }
  }

  void applyMidi(const RenderEvent& event) noexcept {
    const auto status = event.midi[0];
    if (status == 0xffU) {
      reset();
      return;
    }
    if ((status & 0x80U) == 0U) return;
    const auto kind = static_cast<std::uint8_t>(status & 0xf0U);
    const auto channel = static_cast<std::uint8_t>(status & 0x0fU);
    if (kind == 0x90U || kind == 0x80U) {
      if (event.midiSize < 3U || event.midi[1] > 127U || event.midi[2] > 127U) return;
      if (kind == 0x90U) noteOn(channel, event.midi[1], event.midi[2]);
      else noteOff(channel, event.midi[1]);
      return;
    }
    if (event.midiSize < 2U) return;
    const auto data = event.midi[1];
    if (data > 127U) return;
    if (kind == 0xc0U) {
      channels_[channel].program = data;
    } else if (kind == 0xb0U && event.midiSize >= 3U && event.midi[2] <= 127U) {
      const auto value = event.midi[2];
      auto& state = channels_[channel];
      switch (data) {
        case 7U: state.volume = value; break;
        case 1U: {
          state.modulation = value;
          state.modulationReceived = true;
          const auto depth = mu10_experimental_oboe_pitch_depth(value);
          for (const auto& voice : voices_) {
            if (voice.active && voice.channel == channel &&
                voice.hasSoftwareReferenceOboeEnvelope)
              mu10_experimental_lfo_set_pitch_depth(&lfos_[voice.lfoSlot], depth);
          }
          break;
        }
        case 10U: state.pan = value; break;
        case 11U: state.expression = value; break;
        case 64U: {
          const bool down = value >= 64U;
          if (state.sustain && !down) {
            for (auto& voice : voices_) {
              if (voice.active && voice.channel == channel && voice.heldBySustain) {
                beginRelease(voice);
              }
            }
          }
          state.sustain = down;
          break;
        }
        case 120U: allNotesOff(channel, true); break;
        case 121U: {
          state.volume = 127U;
          state.expression = 127U;
          state.pan = 64U;
          state.bend = 8192U;
          state.sustain = false;
          for (auto& voice : voices_) {
            if (voice.active && voice.channel == channel) {
              voice.stepQ32 = pitchStep(voice.key, voice.zoneIndex, state.bend);
              if (voice.heldBySustain) releaseVoice(voice);
            }
          }
          break;
        }
        case 123U: allNotesOff(channel, false); break;
        default: break;
      }
    } else if (kind == 0xe0U && event.midiSize >= 3U && event.midi[2] <= 127U) {
      const auto bend = static_cast<std::uint16_t>(event.midi[1] |
                                                   (event.midi[2] << 7U));
      channels_[channel].bend = bend;
      for (auto& voice : voices_) {
        if (voice.active && voice.channel == channel)
          voice.stepQ32 = pitchStep(voice.key, voice.zoneIndex, bend);
      }
    }
  }

  std::shared_ptr<const PianoPcmAsset> asset_;
  double sampleRate_{};
  std::uint32_t maximumBlockSize_{};
  std::array<ChannelState, 16> channels_{};
  std::array<Voice, kVoiceCount> voices_{};
  std::array<mu10_experimental_lfo_state, kVoiceCount> lfos_{};
  std::array<std::array<std::uint16_t, 128>, 128> zoneIndexByProgramKey_{};
  std::vector<std::vector<std::uint64_t>> zonePitchStepsQ32_;
  std::array<double, 16384> bendRatios_{};
  std::array<float, 3> releaseCoefficients_{};
  float key72ReleaseTailCoefficient_{};
  std::uint64_t key72ReleaseTailStartFrames_{};
  double oboeEnvelopeClockPhase_{};
  std::uint32_t oboeSampleCounter_{};
  std::uint64_t age_{};
};

class ExperimentalPreparedModel final : public PreparedModel {
public:
  ExperimentalPreparedModel(BackendDescriptor descriptor,
                            std::unique_ptr<PreparedRomSet> roms,
                            std::shared_ptr<const PianoPcmAsset> piano)
      : descriptor_(std::move(descriptor)), roms_(std::move(roms)),
        piano_(std::move(piano)) {}
  const BackendDescriptor& backend() const noexcept override { return descriptor_; }
  std::string_view modelId() const noexcept override { return kModelId; }
  std::string_view displayName() const noexcept override {
    return "MU-10 experimental ROM-reference QnD piano and Oboe subset";
  }
  std::span<const RomFingerprint> fingerprints() const noexcept override {
    return roms_->fingerprints();
  }
  [[nodiscard]] std::shared_ptr<const PianoPcmAsset> piano() const noexcept {
    return piano_;
  }
private:
  BackendDescriptor descriptor_;
  std::unique_ptr<PreparedRomSet> roms_;
  std::shared_ptr<const PianoPcmAsset> piano_;
};

class ExperimentalMu10Backend final : public Backend {
public:
  ExperimentalMu10Backend() {
    descriptor_.id = "gehenna.yamaha.mu10.experimental.mame-reference";
    descriptor_.displayName = "MU-10 experimental software-reference subset";
    descriptor_.implementationVersion = "mu10exp-qnd-piano-oboe-cc1-v0.3.11";
    descriptor_.capabilities = {
        true, false, true, true, false, RealtimeClass::safe,
        {"gehenna.yamaha.mu10.experimental.opt-in",
         "software-reference-only", "piano-program0-wave37-and-oboe-program68",
         "piano-bounded-zones-48-57-through-62-and-72",
         "oboe-program68-key-zones-36-through-96-row-bounded-qnd-pitch",
         "oboe-program68-mame-qk-curve-with-grid-backed-key-offsets",
         "oboe-program68-glo-qk-full-61-key-velocity-matrix-verified",
         "oboe-keys-36-through-61-rom-row-0492d0-format-db",
         "oboe-keys-62-through-69-rom-row-0492e0-format-40",
         "oboe-keys-70-through-75-rom-row-0492f0-format-d7",
         "oboe-keys-76-through-86-rom-row-049300-format-40",
         "oboe-keys-87-through-96-rom-row-0491c0-format-40",
         "oboe-per-key-mame-captured-pitch-words-36-through-96",
         "oboe-timed-attack-zero-attenuation-mame-reference-correction",
         "oboe-dry-send-register-400541-captured-zero",
         "oboe-observed-default-pan-byte-22-mame-attenuation",
         "unmapped-keys-silent",
         "MAME-SWP00-DPCM", "carried-loop-state-for-mapped-zones",
         "MAME-SWP00-lowpass-filter-with-three-key-QK-table",
         std::string(kVelocityProfile),
         "mame-decay-speed-ratio-scaled-from-h1-key60-100ms-anchor-not-firmware-law",
         "key72-h1-single-session-piecewise-release-280ms-210ms-tail-candidate"}};
  }

  const BackendDescriptor& descriptor() const noexcept override { return descriptor_; }

  ProbeReport probe(const std::span<const RomImageView> images) const override {
    const auto* definition = findPinnedRomSet("yamaha.mu10.v0.05");
    if (definition == nullptr) return {};
    auto result = probePinnedRomSet(*definition, images);
    result.backendId = descriptor_.id;
    result.displayName = descriptor_.displayName;
    result.caveats.push_back(
        "Experimental PCM route is software-reference only; no native-device parity claim.");
    return result;
  }

  PreparationResult prepare(const std::span<const RomImageView> images) const override {
    PreparationResult result;
    result.probe = probe(images);
    if (!result.probe.complete() || result.probe.confidence != MatchConfidence::exact) {
      result.error = "The exact pinned MU-10 v0.05 control/wave ROM pair is required";
      return result;
    }
    const auto* definition = findPinnedRomSet("yamaha.mu10.v0.05");
    if (definition == nullptr) {
      result.error = "The exact MU-10 ROM set is absent from the ADEL pin manifest";
      return result;
    }
    auto prepared = preparePinnedRomSet(*definition, images);
    if (!prepared) {
      result.error = std::move(prepared.error);
      return result;
    }
    const auto* control = prepared.model->find("yamaha-mu10-v005-control-reference");
    const auto* wave = prepared.model->find("yamaha-mu10-v005-wave-reference");
    if (control == nullptr || wave == nullptr) {
      result.error = "The matched MU-10 pair did not retain both ROM images";
      return result;
    }
    std::vector<std::byte> transformed(control->bytes.size());
    const auto transformStatus = gehenna_adel_mu10_transform_control_rom(
        reinterpret_cast<const std::uint8_t*>(control->bytes.data()),
        control->bytes.size(), reinterpret_cast<std::uint8_t*>(transformed.data()),
        transformed.size());
    const auto expectedTransform = Sha256Digest::fromHex(
        "596c6b3ed632dc013aaa747f817cf65c7e96ba2d74a1aa9a50cf09f6da7281d8");
    if (transformStatus != GEHENNA_ADEL_MU10_TRANSFORM_OK ||
        sha256(transformed) != expectedTransform) {
      result.error = "The transformed control ROM failed the pinned v0.05 marker/hash";
      return result;
    }

    struct RowRecipe {
      std::size_t offset;
      std::uint8_t firstKey;
      std::uint8_t lastKey;
      std::uint8_t softwareReferenceDecaySpeedByte;
      std::array<std::uint8_t, 16> bytes;
    };
    // Natural MAME observations bind these rows for keys 48, 57, 58, 61, 62,
    // and 72; direct key-59/60 traces retain the central row. Each outer row
    // remains a singleton because its neighboring sample identity is distinct.
    constexpr std::array<RowRecipe, 5> rows{{
        {0x475c0U, 48U, 48U, 0x38U,
         {0x00, 0x3b, 0x2a, 0x00, 0x4d, 0xfa, 0x00, 0x49,
          0xab, 0x09, 0x0f, 0xf8, 0xd7, 0x00, 0x2c, 0x31}},
        {0x475e0U, 57U, 57U, 0x3cU,
         {0x00, 0x43, 0x29, 0x00, 0x4d, 0xc8, 0x00, 0x4b,
          0x3c, 0x0a, 0x47, 0x90, 0xd7, 0x00, 0x36, 0x39}},
        {0x475f0U, 58U, 61U, 0x3cU,
         {0x00, 0x47, 0x29, 0x00, 0x52, 0x70, 0x00, 0x3f,
          0xa3, 0x0a, 0xe5, 0x40, 0xd2, 0x00, 0x3a, 0x3d}},
        {0x47600U, 62U, 62U, 0x3cU,
         {0x00, 0x4b, 0x29, 0x00, 0x51, 0xd1, 0x00, 0x42,
          0xac, 0x0b, 0x76, 0xb8, 0xdf, 0x00, 0x3e, 0x41}},
        {0x47620U, 72U, 72U, 0x3eU,
         {0x00, 0x53, 0x27, 0x00, 0x31, 0x91, 0x00, 0x2f,
          0xae, 0x0c, 0x4b, 0x76, 0xdb, 0x00, 0x46, 0x48}},
    }};
    struct PitchRecipe {
      std::uint8_t key;
      std::uint16_t word;
      std::uint32_t mameStepQ15;
    };
    constexpr std::array<PitchRecipe, 8> pitchRecipes{{
        {48U, 0x0458U, 0x4580U}, {57U, 0x0499U, 0x4990U},
        {58U, 0xf7bbU, 0x3dd8U}, {59U, 0x0419U, 0x4190U},
        {60U, 0x0457U, 0x4570U}, {61U, 0x0499U, 0x4990U},
        {62U, 0xf7bbU, 0x3dd8U}, {72U, 0x0456U, 0x4560U},
    }};
    constexpr std::size_t pitchTableOffset = 0x100U;
    const auto* pitchTable = reinterpret_cast<const std::uint8_t*>(
        transformed.data() + pitchTableOffset);
    auto piano = std::make_shared<PianoPcmAsset>();
    std::array<std::uint32_t, 128> pitchStepsByKey{};
    for (const auto& recipe : pitchRecipes) {
      const auto key = static_cast<std::int32_t>(recipe.key);
      auto pitchWord = recipe.word;
      if (key >= 58 && key <= 61) {
        const auto input = kRootAccumulatorWord +
                           (key - static_cast<std::int32_t>(kRootKey)) *
                               kAccumulatorPerKey;
        mu10_word_result converted{};
        if (mu10_word_convert(pitchTable, MU10_WORD_TABLE_BYTES, input,
                              0U, 0U, 0U, &converted) != 0 ||
            converted.packed_word != recipe.word) {
          result.error = "The transformed-ROM pitch conversion differs from the bounded firmware-reference cases";
          return result;
        }
        pitchWord = converted.packed_word;
      }
      const auto step = mu10_mame_swp00_pitch_step_q15(pitchWord);
      if (step != recipe.mameStepQ15) {
        result.error = "The MAME-reference pitch step differs from the bounded register cases";
        return result;
      }
      pitchStepsByKey[recipe.key] = step;
    }

    const auto* controlBytes = reinterpret_cast<const std::uint8_t*>(
        transformed.data());
    const auto* waveBytes = reinterpret_cast<const std::uint8_t*>(
        wave->bytes.data());
    const auto oboePitchStepForKey = [&](const std::uint8_t key) {
      if (key < 12U || key > 107U) {
        result.error = "An Oboe pitch lookup requested a key outside the captured matrix";
        return std::uint32_t{0U};
      }
      const std::size_t index = static_cast<std::size_t>(key - 12U);
      const auto step = mu10_mame_swp00_pitch_step_q15(kOboePitchWords[index]);
      if (step == 0U || step != kOboeMameStepsQ15[index]) {
        result.error = "A captured Oboe pitch word differs from its pinned MAME comparator step";
        return std::uint32_t{0U};
      }
      return step;
    };
    const auto setOboeRegisterMetadata = [&](PianoPcmZone& zone) {
      if (zone.firstKey < 12U || zone.lastKey > 107U ||
          zone.firstKey > zone.lastKey) {
        result.error = "An Oboe filter-offset range is outside the captured key matrix";
        return false;
      }
      zone.softwareReferenceOboeQkOffsetsByKey.reserve(
          static_cast<std::size_t>(zone.lastKey - zone.firstKey) + 1U);
      zone.softwareReferenceOboeGloOffsetsByKey.reserve(
          static_cast<std::size_t>(zone.lastKey - zone.firstKey) + 1U);
      zone.applySoftwareReferenceOboeEnvelope = true;
      zone.softwareReferenceOboeAttackSpeedByte = zone.firstKey >= 87U
          ? 0xE0U : 0x7FU;
      zone.softwareReferenceOboeAttackLevelByte = zone.firstKey >= 87U
          ? 0xFFU : 0x00U;
      zone.softwareReferenceOboeDecaySpeedByte = 0x22U;
      zone.softwareReferenceOboeDecayLevelByte = 0x00U;
      zone.softwareReferenceOboeDrySendByte = 0x00U;
      zone.softwareReferenceOboeNoteOffDecaySpeedByte = zone.firstKey >= 87U
          ? 0xD0U : 0xCCU;
      zone.softwareReferenceOboeNoteOffDecayLevelByte = 0xFFU;
      for (std::uint16_t key = zone.firstKey; key <= zone.lastKey; ++key) {
        zone.softwareReferenceOboeQkOffsetsByKey.push_back(
            kOboeQkOffsets[static_cast<std::size_t>(key - 12U)]);
        zone.softwareReferenceOboeGloOffsetsByKey.push_back(
            key >= 87U && key <= 97U ? 4 : 0);
      }
      return true;
    };
    for (const auto& recipe : rows) {
      if (recipe.offset > transformed.size() ||
          recipe.bytes.size() > transformed.size() - recipe.offset ||
          std::memcmp(controlBytes + recipe.offset, recipe.bytes.data(),
                      recipe.bytes.size()) != 0) {
        result.error = "A MAME-observed zone record differs from the transformed v0.05 control ROM";
        return result;
      }
      const auto* row = controlBytes + recipe.offset;
      const std::size_t startOffset =
          (static_cast<std::size_t>(row[4]) << 8U) | row[5];
      const std::size_t loopLength =
          (static_cast<std::size_t>(row[6]) << 16U) |
          (static_cast<std::size_t>(row[7]) << 8U) | row[8];
      const std::size_t waveAddress =
          (static_cast<std::size_t>(row[9]) << 16U) |
          (static_cast<std::size_t>(row[10]) << 8U) | row[11];
      const auto format = row[12];
      if (waveAddress + 1U < startOffset ||
          startOffset > std::numeric_limits<std::size_t>::max() - loopLength) {
        result.error = "A transformed MU-10 zone contains an invalid wave interval";
        return result;
      }
      const std::size_t byteCount = startOffset + loopLength;
      const std::size_t firstByte = waveAddress + 1U - startOffset;
      if (firstByte > wave->bytes.size() ||
          byteCount > wave->bytes.size() - firstByte) {
        result.error = "A MAME-observed wave interval is outside the exact wave ROM";
        return result;
      }
      const auto* input = waveBytes + firstByte;
      PianoPcmZone zone;
      zone.firstKey = recipe.firstKey;
      zone.lastKey = recipe.lastKey;
      zone.softwareReferenceDecaySpeedByte = recipe.softwareReferenceDecaySpeedByte;
      zone.pitchStepsQ15.resize(
          static_cast<std::size_t>(recipe.lastKey - recipe.firstKey) + 1U);
      for (std::size_t key = recipe.firstKey; key <= recipe.lastKey; ++key) {
        const auto step = pitchStepsByKey[key];
        if (step == 0U) {
          result.error = "A mapped key lacks a directly captured bounded pitch word";
          return result;
        }
        zone.pitchStepsQ15[key - recipe.firstKey] = step;
      }
      zone.samples.resize(byteCount + 1U);
      const auto decodeStatus = mu10_experimental_dpcm_decode(
          format, input, byteCount, zone.samples.data(), zone.samples.size());
      if (decodeStatus != MU10_EXPERIMENTAL_DPCM_OK) {
        result.error = "A bounded MAME-reference DPCM interval did not decode";
        return result;
      }
      zone.steadyLoopSamples.resize(loopLength);
      const auto loopStatus = mu10_experimental_dpcm_decode_steady_loop(
          format, input, startOffset, input + startOffset, loopLength,
          zone.steadyLoopSamples.data(), zone.steadyLoopSamples.size());
      if (loopStatus != MU10_EXPERIMENTAL_DPCM_OK) {
        result.error = "A mapped DPCM loop does not return to a stable carried predictor state";
        return result;
      }
      zone.loopStart = static_cast<std::uint32_t>(startOffset);
      zone.loopEnd = static_cast<std::uint32_t>(startOffset + loopLength);
      piano->zones.push_back(std::move(zone));
    }

    // First bounded Oboe route: the offline program-68 sweep selects this
    // 12-bit row for keys 62-69. The root playback step is the settled
    // recurring write captured at key 68;
    // other steps are an explicitly approximate equal-tempered transposition.
    constexpr std::size_t oboeRowOffset = 0x492e0U;
    constexpr std::array<std::uint8_t, 16> oboeRow{
        0x00U, 0x4fU, 0xf9U, 0x00U, 0x01U, 0xc0U, 0x00U, 0x00U,
        0x38U, 0x1cU, 0x9cU, 0x22U, 0x40U, 0x00U, 0x3eU, 0x45U};
    if (oboeRowOffset > transformed.size() ||
        oboeRow.size() > transformed.size() - oboeRowOffset ||
        std::memcmp(controlBytes + oboeRowOffset, oboeRow.data(), oboeRow.size()) != 0) {
      result.error = "The bounded Oboe row differs from the transformed v0.05 control ROM";
      return result;
    }
    constexpr std::size_t oboeStart = 0x01c0U;
    constexpr std::size_t oboeLoopLength = 0x0038U;
    constexpr std::size_t oboeWaveAddress = 0x1c9c22U;
    constexpr std::size_t oboeSampleCount = oboeStart + oboeLoopLength;
    constexpr std::size_t oboeDecodedCount = oboeSampleCount + 1U;
    PianoPcmZone oboe;
    oboe.program = 68U;
    oboe.firstKey = 62U;
    oboe.lastKey = 69U;
    oboe.applySoftwareReferenceFilter = true;
    oboe.softwareReferenceDecaySpeedByte = 0x3cU;
    oboe.samples.resize(oboeDecodedCount);
    for (std::size_t index = 0U; index < oboeDecodedCount; ++index) {
      if (!decodeMame12Sample(waveBytes, wave->bytes.size(),
                              static_cast<std::uint32_t>(oboeWaveAddress),
                              static_cast<std::int64_t>(index) -
                                  static_cast<std::int64_t>(oboeStart),
                              oboe.samples[index])) {
        result.error = "The bounded Oboe 12-bit read falls outside the exact wave ROM";
        return result;
      }
    }
    oboe.loopStart = static_cast<std::uint32_t>(oboeStart);
    oboe.loopEnd = static_cast<std::uint32_t>(oboeSampleCount);
    constexpr std::uint32_t oboeRootStepQ15 = 0x4390U;
    if (kOboePitchWords[68U - 12U] != 0x0439U ||
        oboePitchStepForKey(68U) != oboeRootStepQ15) {
      result.error = "The bounded Oboe root step differs from the captured MAME comparator word";
      return result;
    }
    oboe.pitchStepsQ15.reserve(8U);
    for (std::uint8_t key = oboe.firstKey; key <= oboe.lastKey; ++key) {
      const auto step = oboePitchStepForKey(key);
      if (step == 0U) return result;
      oboe.pitchStepsQ15.push_back(step);
    }
    if (!setOboeRegisterMetadata(oboe)) return result;
    piano->zones.push_back(std::move(oboe));

    // Fresh-reset MAME captures for keys 12-61 all select this descriptor row;
    // keys 12-35 use the same descriptor and DPCM source as keys 36-61. Pitch
    // words are retained per key as software-reference register observations.
    constexpr std::size_t oboeLowRowOffset = 0x492d0U;
    constexpr std::array<std::uint8_t, 16> oboeLowRow{
        0x00U, 0x49U, 0x09U, 0x00U, 0x03U, 0xbdU, 0x00U, 0x00U,
        0x50U, 0x1cU, 0x99U, 0x2eU, 0xdbU, 0x00U, 0x00U, 0x3dU};
    if (oboeLowRowOffset > transformed.size() ||
        oboeLowRow.size() > transformed.size() - oboeLowRowOffset ||
        std::memcmp(controlBytes + oboeLowRowOffset, oboeLowRow.data(),
                    oboeLowRow.size()) != 0) {
      result.error = "The bounded lower Oboe row differs from transformed v0.05 control ROM";
      return result;
    }
    constexpr std::size_t oboeLowStart = 0x03bdU;
    constexpr std::size_t oboeLowLoopLength = 0x50U;
    constexpr std::size_t oboeLowWaveAddress = 0x1c992eU;
    constexpr std::size_t oboeLowSampleCount = oboeLowStart + oboeLowLoopLength;
    constexpr std::size_t oboeLowByteCount = oboeLowSampleCount;
    constexpr std::size_t oboeLowFirstByte =
        oboeLowWaveAddress + 1U - oboeLowStart;
    if (oboeLowFirstByte > wave->bytes.size() ||
        oboeLowByteCount > wave->bytes.size() - oboeLowFirstByte) {
      result.error = "The lower Oboe wave interval falls outside the exact wave ROM";
      return result;
    }
    const auto* oboeLowInput = waveBytes + oboeLowFirstByte;
    PianoPcmZone oboeLow;
    oboeLow.program = 68U;
    oboeLow.firstKey = 12U;
    oboeLow.lastKey = 61U;
    oboeLow.applySoftwareReferenceFilter = true;
    oboeLow.softwareReferenceDecaySpeedByte = 0x3cU;
    oboeLow.samples.resize(oboeLowByteCount + 1U);
    const auto oboeLowDecodeStatus = mu10_experimental_dpcm_decode(
        oboeLowRow[12], oboeLowInput, oboeLowByteCount,
        oboeLow.samples.data(), oboeLow.samples.size());
    if (oboeLowDecodeStatus != MU10_EXPERIMENTAL_DPCM_OK) {
      result.error = "The lower Oboe compressed sample interval did not decode";
      return result;
    }
    oboeLow.steadyLoopSamples.resize(oboeLowLoopLength);
    const auto oboeLowLoopStatus = mu10_experimental_dpcm_decode_steady_loop(
        oboeLowRow[12], oboeLowInput, oboeLowStart,
        oboeLowInput + oboeLowStart, oboeLowLoopLength,
        oboeLow.steadyLoopSamples.data(), oboeLow.steadyLoopSamples.size());
    if (oboeLowLoopStatus != MU10_EXPERIMENTAL_DPCM_OK) {
      result.error = "The lower Oboe DPCM loop has no stable carried predictor state";
      return result;
    }
    oboeLow.loopStart = static_cast<std::uint32_t>(oboeLowStart);
    oboeLow.loopEnd = static_cast<std::uint32_t>(oboeLowSampleCount);
    if (kOboePitchWords[36U - 12U] != 0xd797U ||
        oboePitchStepForKey(36U) != 0x0f2eU) {
      result.error = "The lower Oboe key-36 pitch anchor differs from the captured MAME comparator";
      return result;
    }
    oboeLow.pitchStepsQ15.reserve(50U);
    for (std::uint8_t key = oboeLow.firstKey; key <= oboeLow.lastKey; ++key) {
      const auto step = oboePitchStepForKey(key);
      if (step == 0U) return result;
      oboeLow.pitchStepsQ15.push_back(step);
    }
    if (!setOboeRegisterMetadata(oboeLow)) return result;
    piano->zones.push_back(std::move(oboeLow));

    constexpr std::array<std::uint8_t, 16> oboeHighLowRow{
        0x00U, 0x55U, 0x09U, 0x00U, 0x01U, 0x96U, 0x00U, 0x00U,
        0x28U, 0x1cU, 0x9eU, 0x12U, 0xd7U, 0x00U, 0x46U, 0x4bU};
    constexpr std::array<std::uint8_t, 16> oboeHighMiddleRow{
        0x00U, 0x5bU, 0xf9U, 0x00U, 0x01U, 0x32U, 0x00U, 0x00U,
        0x1cU, 0x1cU, 0xa0U, 0x0cU, 0x40U, 0x00U, 0x4cU, 0x56U};
    constexpr std::array<std::uint8_t, 16> oboeTopRow{
        0x02U, 0x49U, 0x09U, 0x00U, 0x0cU, 0x0aU, 0x00U, 0x00U,
        0x50U, 0x22U, 0x3cU, 0x98U, 0x40U, 0x00U, 0x4dU, 0x61U};
    constexpr std::array<std::uint8_t, 16> oboeTopRow2{
        0x00U, 0x4dU, 0x15U, 0x00U, 0x09U, 0xe8U, 0x00U, 0x00U,
        0x40U, 0x1cU, 0x95U, 0x0aU, 0x43U, 0x0fU, 0x62U, 0x6fU};
    const auto appendOboeRow = [&](const std::size_t rowOffset,
                                   const std::array<std::uint8_t, 16>& expectedRow,
                                   const std::uint8_t firstKey,
                                   const std::uint8_t lastKey,
                                   const std::uint8_t pitchAnchorKey,
                                   const std::uint16_t pitchAnchorWord) {
      if (rowOffset > transformed.size() ||
          expectedRow.size() > transformed.size() - rowOffset ||
          std::memcmp(controlBytes + rowOffset, expectedRow.data(),
                      expectedRow.size()) != 0) {
        result.error = "An upper Oboe row differs from transformed v0.05 control ROM";
        return false;
      }
      const auto* row = controlBytes + rowOffset;
      const std::size_t start =
          (static_cast<std::size_t>(row[4]) << 8U) | row[5];
      const std::size_t loopLength =
          (static_cast<std::size_t>(row[6]) << 16U) |
          (static_cast<std::size_t>(row[7]) << 8U) | row[8];
      const std::size_t waveAddress =
          (static_cast<std::size_t>(row[9]) << 16U) |
          (static_cast<std::size_t>(row[10]) << 8U) | row[11];
      if (waveAddress + 1U < start ||
          start > std::numeric_limits<std::size_t>::max() - loopLength) {
        result.error = "An upper Oboe row has an invalid wave interval";
        return false;
      }
      const std::size_t sampleCount = start + loopLength;
      const std::size_t firstByte = waveAddress + 1U - start;
      if (firstByte > wave->bytes.size() ||
          sampleCount > wave->bytes.size() - firstByte) {
        result.error = "An upper Oboe sample interval exceeds the exact wave ROM";
        return false;
      }
      const std::uint8_t format = row[12];
      PianoPcmZone zone;
      zone.program = 68U;
      zone.firstKey = firstKey;
      zone.lastKey = lastKey;
      zone.applySoftwareReferenceFilter = true;
      zone.softwareReferenceDecaySpeedByte = 0x3cU;
      zone.samples.resize(sampleCount + 1U);
      const std::uint8_t formatFamily = static_cast<std::uint8_t>(format >> 6U);
      if (formatFamily == 1U) {
        zone.softwareReferenceLoopAdjustmentQ15 =
            static_cast<std::uint16_t>((static_cast<std::uint32_t>(format) << 9U) & 0x7e00U);
        for (std::size_t index = 0U; index <= sampleCount; ++index) {
          if (!decodeMame12Sample(
                  waveBytes, wave->bytes.size(),
                  static_cast<std::uint32_t>(waveAddress),
                  static_cast<std::int64_t>(index) -
                      static_cast<std::int64_t>(start),
                  zone.samples[index])) {
            result.error = "An upper Oboe 12-bit read exceeds the exact wave ROM";
            return false;
          }
        }
      } else if (formatFamily == 3U) {
        const auto* input = waveBytes + firstByte;
        const auto decodeStatus = mu10_experimental_dpcm_decode(
            format, input, sampleCount, zone.samples.data(), zone.samples.size());
        if (decodeStatus != MU10_EXPERIMENTAL_DPCM_OK) {
          result.error = "An upper Oboe compressed sample interval did not decode";
          return false;
        }
        zone.steadyLoopSamples.resize(loopLength);
        const auto loopStatus = mu10_experimental_dpcm_decode_steady_loop(
            format, input, start, input + start, loopLength,
            zone.steadyLoopSamples.data(), zone.steadyLoopSamples.size());
        if (loopStatus != MU10_EXPERIMENTAL_DPCM_OK) {
          result.error = "An upper Oboe compressed loop has no stable carried predictor state";
          return false;
        }
      } else {
        result.error = "An upper Oboe row has an unsupported MAME SWP00 format family";
        return false;
      }
      zone.loopStart = static_cast<std::uint32_t>(start);
      zone.loopEnd = static_cast<std::uint32_t>(sampleCount);
      if (pitchAnchorKey < firstKey || pitchAnchorKey > lastKey ||
          kOboePitchWords[static_cast<std::size_t>(pitchAnchorKey - 12U)] !=
              pitchAnchorWord || oboePitchStepForKey(pitchAnchorKey) == 0U) {
        result.error = "An upper Oboe pitch anchor differs from the captured key matrix";
        return false;
      }
      zone.pitchStepsQ15.reserve(
          static_cast<std::size_t>(lastKey - firstKey) + 1U);
      for (std::uint8_t key = firstKey; key <= lastKey; ++key) {
        const auto step = oboePitchStepForKey(key);
        if (step == 0U) return false;
        zone.pitchStepsQ15.push_back(step);
      }
      if (!setOboeRegisterMetadata(zone)) return false;
      piano->zones.push_back(std::move(zone));
      return true;
    };
    if (!appendOboeRow(0x492f0U, oboeHighLowRow, 70U, 75U, 70U, 0xf6c3U) ||
        !appendOboeRow(0x49300U, oboeHighMiddleRow, 76U, 86U, 76U, 0xf6b3U) ||
        !appendOboeRow(0x491c0U, oboeTopRow, 87U, 97U, 87U, 0x2483U) ||
        !appendOboeRow(0x491d0U, oboeTopRow2, 98U, 107U, 98U, 0x26cfU))
      return result;

    result.model = std::make_unique<ExperimentalPreparedModel>(
        descriptor_, std::move(prepared.model), std::move(piano));
    result.probe.caveats.push_back(
        "The first DPCM traversal and stable carried-state loop are prepared from the MAME model; interpolation and fractional-position behavior remain approximate.");
    result.probe.caveats.push_back(
        "Attack/release, velocity, pitch-bend range, pan law, and host-clock adaptation are experimental approximations.");
    result.probe.caveats.push_back(
        "The active per-voice low-pass filter uses pinned MAME software-reference equations and a velocity Q/K table observed at keys 48, 60, and 72; it is not a native SWP00 law.");
    return result;
  }

  InstanceResult createInstance(const PreparedModel& model, const double sampleRate,
                                const std::uint32_t maximumBlockSize) const override {
    const auto* experimental = dynamic_cast<const ExperimentalPreparedModel*>(&model);
    if (experimental == nullptr || model.backend().id != descriptor_.id)
      return {nullptr, "Prepared model belongs to another MU-10 experimental backend"};
    if (!std::isfinite(sampleRate) || sampleRate < 8000.0 || sampleRate > 384000.0 ||
        maximumBlockSize == 0U)
      return {nullptr, "A finite supported sample rate and nonzero block size are required"};
    return {std::make_unique<PianoInstance>(experimental->piano(), sampleRate,
                                            maximumBlockSize), {}};
  }

private:
  BackendDescriptor descriptor_;
};

} // namespace

std::unique_ptr<gehenna::adel::EngineInstance> createPianoInstance(
    std::shared_ptr<const PianoPcmAsset> asset, const double sampleRate,
    const std::uint32_t maximumBlockSize) {
  if (!asset || !std::isfinite(sampleRate) || sampleRate < 8000.0 ||
      sampleRate > 384000.0 || maximumBlockSize == 0U ||
      !validPianoAsset(*asset))
    return nullptr;
  return std::make_unique<PianoInstance>(std::move(asset), sampleRate,
                                         maximumBlockSize);
}

std::unique_ptr<gehenna::adel::Backend> createBackend() {
  return std::make_unique<ExperimentalMu10Backend>();
}

} // namespace romnezia::mu10::experimental
