#include "gehenna/adel/backends/sc88_pitch.h"

#include "gehenna/adel/backends/sc88_dry_voice.h"

#include <cmath>

namespace gehenna::adel::backends {

namespace {

constexpr double kQ14PerOctave = 16384.0;
constexpr double kSemitonesPerOctave = 12.0;

double decodeMasterTuneSemitones(const MidiGlobalState& global) noexcept {
  const auto raw =
    (static_cast<std::uint16_t>(global.masterTune[0]) << 12U) |
    (static_cast<std::uint16_t>(global.masterTune[1]) << 8U) |
    (static_cast<std::uint16_t>(global.masterTune[2]) << 4U) |
    static_cast<std::uint16_t>(global.masterTune[3]);
  // Roland's centered nibble value is expressed in 0.1-cent steps.
  return static_cast<double>(static_cast<int>(raw) - 0x0400) / 1000.0;
}

} // namespace

Sc88StaticPitchContext makeSc88StaticPitchContext(
    const std::uint8_t midiNote,
    const Sc88SampleDescriptor& descriptor,
    const Sc88MultisampleZone& zone,
    const Sc88ToneCommonForensics& tone,
    const Sc88TonePartialForensics& partial) noexcept {
  return {
    midiNote,
    descriptor.rootKey,
    descriptor.initialPitch,
    descriptor.sustainPitch,
    partial.rawFinePitch,
    partial.rawPitchKeyFollow,
    partial.coarsePitch,
    zone.rawPitchRatioDelta,
    tone.rawPitchCurve,
  };
}

double sc88Q14PitchRatio(const std::int32_t rawPitchQ14) noexcept {
  return std::exp2(static_cast<double>(rawPitchQ14) / kQ14PerOctave);
}

Sc88DryPitch resolveSc88DryPitch(
    const Sc88StaticPitchContext& context,
    const double outputSampleRate) noexcept {
  const auto pointClockIncrement = provisionalSc88RootPhaseIncrement(outputSampleRate);
  if (pointClockIncrement <= 0.0) return {};

  const auto keyFollowRatio =
    static_cast<double>(context.partialKeyFollowQ14) / kQ14PerOctave;
  const auto tunedKey = 60.0 +
    (static_cast<double>(context.midiNote) - 60.0) * keyFollowRatio +
    static_cast<double>(context.partialCoarsePitchSemitones);
  const auto semitonesFromRoot =
    tunedKey - static_cast<double>(context.sampleRootKey) +
    static_cast<double>(context.partialFinePitchQ14) *
      kSemitonesPerOctave / kQ14PerOctave;
  const auto initialRatio = std::exp2(
    semitonesFromRoot / kSemitonesPerOctave +
    static_cast<double>(context.descriptorInitialPitchQ14) / kQ14PerOctave);
  const auto initial = pointClockIncrement * initialRatio;
  const auto sustain = initial * sc88Q14PitchRatio(
    context.descriptorSustainPitchQ14);
  if (!std::isfinite(initial) || !std::isfinite(sustain) ||
      initial <= 0.0 || sustain <= 0.0) return {};

  return {initial, sustain, semitonesFromRoot, keyFollowRatio};
}

double sc88GsPitchOffsetSemitones(
    const MidiChannelState& part,
    const MidiGlobalState& global,
    const std::uint8_t midiNote,
    const std::int16_t partialKeyFollowQ14) noexcept {
  const auto bend =
    static_cast<double>(static_cast<int>(part.pitchBend) - 8192) / 8192.0 *
    static_cast<double>(part.pitchBendSensitivity);
  const auto fineTune =
    static_cast<double>(static_cast<int>(part.masterFineTune) - 8192) / 8192.0;
  const auto keyFollow =
    static_cast<double>(partialKeyFollowQ14) / kQ14PerOctave;
  const auto scaleTune =
    static_cast<double>(static_cast<int>(part.scaleTuning[midiNote % 12U]) - 64) /
    100.0 * keyFollow;

  return bend + fineTune +
    static_cast<double>(static_cast<int>(part.masterCoarseTune) - 64) +
    static_cast<double>(static_cast<int>(part.keyShift) - 64) +
    static_cast<double>(static_cast<int>(global.masterKeyShift) - 64) +
    scaleTune + decodeMasterTuneSemitones(global);
}

} // namespace gehenna::adel::backends
