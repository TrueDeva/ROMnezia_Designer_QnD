#pragma once

#include "gehenna/adel/backends/sc88_control_rom.h"
#include "gehenna/adel/midi_state.h"

#include <cstdint>

namespace gehenna::adel::backends {

/**
 * Lossless inputs to the static SC-88 pitch path.
 *
 * Descriptor initial/sustain pitch, partial fine pitch, and partial key
 * follow are native Q14-per-octave values. The zone word and tone-common
 * pitch-curve selector are carried for diagnostics but deliberately remain
 * unapplied until their XP/SCCore behavior is separated by controlled probes.
 */
struct Sc88StaticPitchContext {
  std::uint8_t midiNote{};
  std::uint8_t sampleRootKey{};
  std::int16_t descriptorInitialPitchQ14{};
  std::int16_t descriptorSustainPitchQ14{};
  std::int16_t partialFinePitchQ14{};
  std::int16_t partialKeyFollowQ14{0x4000};
  std::int8_t partialCoarsePitchSemitones{};
  std::uint16_t unconsumedZonePitchRatioDelta{};
  std::uint8_t unconsumedTonePitchCurve{};
};

struct Sc88DryPitch {
  double initialPhaseIncrement{};
  double sustainPhaseIncrement{};
  double staticSemitonesFromSampleRoot{};
  double keyFollowRatio{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return initialPhaseIncrement > 0.0 && sustainPhaseIncrement > 0.0;
  }
};

[[nodiscard]] Sc88StaticPitchContext makeSc88StaticPitchContext(
    std::uint8_t midiNote,
    const Sc88SampleDescriptor& descriptor,
    const Sc88MultisampleZone& zone,
    const Sc88ToneCommonForensics& tone,
    const Sc88TonePartialForensics& partial) noexcept;

/** Convert a signed native Q14-per-octave value into a frequency ratio. */
[[nodiscard]] double sc88Q14PitchRatio(std::int32_t rawPitchQ14) noexcept;

/**
 * Resolve the evidence-backed static pitch terms into attack and loop rates.
 *
 * The descriptor sustain word is a delta activated after the first complete
 * sample traversal. Zone pitch-ratio and tone pitch-curve fields are not yet
 * consumed; the context preserves both so omission stays visible.
 */
[[nodiscard]] Sc88DryPitch resolveSc88DryPitch(
    const Sc88StaticPitchContext& context,
    double outputSampleRate) noexcept;

/** Public GS/RPN tuning applied on top of the owner-ROM static pitch. */
[[nodiscard]] double sc88GsPitchOffsetSemitones(
    const MidiChannelState& part,
    const MidiGlobalState& global,
    std::uint8_t midiNote,
    std::int16_t partialKeyFollowQ14) noexcept;

} // namespace gehenna::adel::backends
