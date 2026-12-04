#pragma once

#include "gehenna/adel/backends/sc88_control_rom.h"
#include "gehenna/adel/backends/sc88_dry_articulation.h"
#include "gehenna/adel/backends/sc88_dry_voice.h"
#include "gehenna/adel/backends/sc88_pitch.h"
#include "gehenna/adel/midi_state.h"
#include "gehenna/adel/render.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace gehenna::adel::backends {

constexpr std::size_t sc88DryAlphaMaximumVoices = 64U;
constexpr std::uint16_t sc88DryAlphaMissingWave = 0xffffU;

struct Sc88DryAlphaNoteBinding {
  std::uint16_t waveIndex{sc88DryAlphaMissingWave};
  Sc88StaticPitchContext pitch{};
  double directInitialPitchRatio{};
  double directSustainPitchRatio{};
  std::uint8_t zoneLevel{127U};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return waveIndex != sc88DryAlphaMissingWave;
  }
};

enum class Sc88DryAlphaSource : std::uint8_t {
  nativeSc88,
  sccoreReference,
  vsc32,
};

struct SccoreReferenceTables {
  std::array<std::uint16_t, 128> levelCurve{};
  std::array<std::uint16_t, 256> amplitudeHigh{};
  std::array<std::uint16_t, 256> amplitudeLow{};
  std::array<std::uint16_t, 128> rateCurve{};
  std::array<std::uint8_t, 2048> velocityCrossfade{};
};

struct Sc88DryAlphaPartial {
  Sc88TonePartialForensics forensics{};
  std::uint16_t rawToneCommonLevel{};
  Sc88DryAlphaSource source{Sc88DryAlphaSource::nativeSc88};
  std::uint8_t sccoreToneLevel{127U};
  std::array<std::uint8_t, 0x6e> sccoreParameters{};
  std::uint8_t vsc32ToneLevel{127U};
  std::array<std::uint8_t, 92> vsc32Parameters{};
  std::array<Sc88DryAlphaNoteBinding, 128> notes{};
};

struct Sc88DryAlphaPatch {
  GsToneMap toneMap{GsToneMap::sc88};
  std::uint8_t bankMsb{};
  std::uint8_t program{};
  std::uint8_t partialCount{};
  std::array<Sc88DryAlphaPartial, 4> partials{};
};

/**
 * Fixed-capacity SC-88 realtime-alpha renderer.
 *
 * Every span and waveform remains owned by the immutable PreparedModel. The
 * constructor and model preparation run off the audio thread. Effect storage
 * is allocated once by the constructor; render() and reset() never allocate,
 * acquire a lock, or perform I/O.
 */
class Sc88DryAlphaEngine final : public EngineInstance {
public:
  Sc88DryAlphaEngine(std::span<const Sc88PreparedDryWave> waves,
                     std::span<const Sc88DryAlphaPatch> patches,
                     const Sc88DryInterpolationKernel& interpolationKernel,
                     double sampleRate,
                     std::uint32_t maximumBlockSize);
  Sc88DryAlphaEngine(std::span<const Sc88PreparedDryWave> waves,
                     std::span<const Sc88DryAlphaPatch> patches,
                     const Sc88DryInterpolationKernel& interpolationKernel,
                     const SccoreReferenceTables& referenceTables,
                     double sampleRate,
                     std::uint32_t maximumBlockSize);
  ~Sc88DryAlphaEngine() override;

  [[nodiscard]] RenderStatus render(RenderBlock block) noexcept override;
  void reset() noexcept override;

  [[nodiscard]] std::size_t activeVoiceCount() const noexcept;
  [[nodiscard]] std::size_t patchCount(GsToneMap toneMap) const noexcept;
  [[nodiscard]] std::uint64_t voiceStealCount() const noexcept {
    return voiceStealCount_;
  }

private:
  struct Voice {
    std::uint64_t noteId{};
    std::uint64_t startOrder{};
    std::uint8_t channel{};
    std::uint8_t note{};
    std::int8_t partialPan{};
    std::int16_t partialPitchKeyFollowQ14{};
    bool keyReleased{};
    bool active{};
    Sc88DryVoice wave;
    Sc88DryTva tva;
    Sc88DryTvf tvf;
  };

  [[nodiscard]] const Sc88DryAlphaPatch* findPatch(
      GsToneMap toneMap, std::uint8_t bankMsb,
      std::uint8_t program) const noexcept;
  [[nodiscard]] Voice& allocateVoice() noexcept;
  void applyEvent(const RenderEvent& event) noexcept;
  void refreshPitch(std::uint8_t channel) noexcept;
  void releaseNote(std::uint8_t channel, std::uint8_t note) noexcept;
  void releaseSustained(std::uint8_t channel) noexcept;
  void renderFrame(float& left, float& right) noexcept;
  void resetEffects() noexcept;

  struct EffectState;

  std::span<const Sc88PreparedDryWave> waves_;
  std::span<const Sc88DryAlphaPatch> patches_;
  const Sc88DryInterpolationKernel* interpolationKernel_{};
  const SccoreReferenceTables* referenceTables_{};
  double sampleRate_{};
  std::uint32_t maximumBlockSize_{};
  GsDeviceState state_;
  std::array<Voice, sc88DryAlphaMaximumVoices> voices_{};
  std::array<bool, midiChannelCount> sustain_{};
  std::uint64_t nextNoteId_{1U};
  std::uint64_t nextStartOrder_{1U};
  std::uint64_t voiceStealCount_{};
  std::unique_ptr<EffectState> effects_;
};

} // namespace gehenna::adel::backends
