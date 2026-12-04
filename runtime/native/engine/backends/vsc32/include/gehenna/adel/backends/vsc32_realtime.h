#pragma once

#include "gehenna/adel/backends/vsc32_waveset.h"
#include "gehenna/adel/backends/vsc32_effects.h"
#include "gehenna/adel/backends/vsc32_voice.h"
#include "gehenna/adel/backends/vsc32_controllers.h"
#include "gehenna/adel/midi_state.h"
#include "gehenna/adel/render.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace gehenna::adel::backends {

constexpr std::size_t vsc32MaximumVoices = 128U;
constexpr std::uint16_t vsc32MissingSample = 0xffffU;

/**
 * Native ADEL scalar renderer for the prepared VSC 3.2 evidence model.
 *
 * This is intentionally a clean-room, deterministic scalar subset:
 * MIDI note/program/bank/volume/sustain handling, typed partial-layer sample
 * selection, mapped signed-8-bit PCM, and evidence-backed scalar effect
 * workspaces are implemented, while unproved tone fields and remaining effect
 * variants are not. All storage is owned
 * by the immutable PreparedModel; render() has
 * no filesystem, DLL, allocation, lock, or UI dependency.
 */
class Vsc32DryEngine final : public EngineInstance {
public:
  Vsc32DryEngine(std::span<const Vsc32PreparedBank> banks,
                 double sampleRate, std::uint32_t maximumBlockSize,
                 Vsc32Profile profile = Vsc32Profile::sc88pro) noexcept;

  // Sound-set selection is a VSC panel/host setting, never MIDI Bank LSB.
  // Call at a render boundary; this performs only fixed-size reset work.
  void selectProfile(Vsc32Profile profile) noexcept;
  [[nodiscard]] Vsc32Profile selectedProfile() const noexcept { return profile_; }

  [[nodiscard]] RenderStatus render(RenderBlock block) noexcept override;
  [[nodiscard]] RenderStatus renderPcm16(Pcm16RenderBlock block) noexcept override;
  void reset() noexcept override;
  [[nodiscard]] std::size_t stateSize() const noexcept override;
  [[nodiscard]] StateStatus serializeState(
      std::span<std::byte> output) const noexcept override;
  [[nodiscard]] StateStatus deserializeState(
      std::span<const std::byte> input) noexcept override;

  [[nodiscard]] std::size_t activeVoiceCount() const noexcept;
  /** Read-only diagnostic count; part is a zero-based physical GS part. */
  [[nodiscard]] std::size_t activeVoiceCount(
      std::uint8_t part, std::uint8_t note) const noexcept;
  [[nodiscard]] std::uint64_t voiceStealCount() const noexcept {
    return voiceStealCount_;
  }
  [[nodiscard]] std::uint32_t nativeBlockFrames() const noexcept {
    return nativeBlockFrames_;
  }

private:
  // A9FB1 owns this ingress history per INPUT MIDI channel, independent of
  // the part receive-channel map. No RPN/NRPN mode bit exists in the owner.
  struct ChannelIngress {
    std::uint16_t parameterSelect{0x3fffU};
    std::uint16_t dataEntry{};
    std::uint8_t dataEntryMsb{};
    std::uint8_t dataEntryLsb{};
  };

  struct VoiceState {
    std::uint8_t bankProfile{0xffU};
    std::uint16_t sampleIndex{vsc32MissingSample};
    std::uint16_t toneIndex{vsc32MissingSample};
    std::uint8_t partialIndex{};
    std::uint8_t channel{};
    std::uint8_t note{};
    std::uint8_t pitchedNote{};
    std::uint64_t startOrder{};
    std::uint64_t listOrder{};
    std::uint64_t groupId{};
    double phase{};
    double baseIncrement{};
    double increment{};
    // B1E79's explicit pitch-domain operands. The pitch-envelope producer and
    // CC#5 admission/duration ramp are bounded when their external owner
    // tables are supplied; private LFO-depth joins remain explicit zero lanes.
    float pitchBaseCents{};
    float pitchRuntimeCents{};
    float pitchEnvelopeCents{};
    float pitchPortamentoCents{};
    float pitchLfoDepthCents{};
    std::array<float, 5U> pitchEnvelopeLevels{};
    std::array<std::uint16_t, 5U> pitchEnvelopeDurations{};
    std::array<float, 4U> pitchEnvelopeSteps{};
    std::uint8_t pitchEnvelopeStage{};
    std::uint16_t pitchEnvelopeTick{};
    bool pitchEnvelopeEnabled{};
    std::uint8_t portamentoSelector{};
    std::uint8_t portamentoSource{0xffU};
    bool portamentoEnabled{};
    std::uint32_t portamentoDuration{};
    float portamentoTargetCents{};
    float portamentoStepCents{};
    std::uint32_t portamentoTick{};
    std::uint64_t nativePhaseQ15{};
    std::uint32_t nativeIncrementQ15{};
    double partialPitchCents{};
    float gain{};
    float envelopeLevel{1.0F};
    float rankingScore{100.0F};
    float envelopeStep{};
    // ADB90's +0x180 lane is the selected drum/key remap.  Keep the
    // per-note controls on the voice so later SysEx changes cannot retarget
    // an already admitted note.
    bool drumVoice{};
    std::uint8_t drumPan{64U};
    std::uint8_t drumReverbSend{127U};
    std::uint8_t drumChorusSend{127U};
    std::uint8_t drumDelaySend{127U};
    std::uint8_t drumLevel{127U};
    std::uint8_t drumAssignGroup{};
    Vsc32TvaStage::State tva{};
    Vsc32TvfSourceContract tvf{};
    float tvfBaseScale{1.0F};
    float tvfVelocityModulation{};
    float tvfBaseCutoffDomain{};
    float tvfBaseVoiceDomain{};
    float tvfEnvelopeDepth{};
    float tvfLfoDepth{};
    float tvfEnvelope{};
    Vsc32TvfEnvelopeState tvfEnvelopeState{};
    bool tvfEnvelopeEnabled{};
    Vsc32NativeTvfCoefficientRampState tvfCoefficient{};
    float tvfCutoffHz{20'000.0F};
    float tvfFilterState{};
    Vsc32NativeTvfPackedState tvfPacked{};
    Vsc32NativeTvfPackedParameters tvfPackedParameters{};
    Vsc32NativeD4E10LaneState tvfD4E10Lane{};
    bool tvfD4E10OwnerEnabled{};
    Vsc32NativeLfoState lfo{};
    std::uint16_t lfoPhaseDenominator{1U};
    std::uint16_t lfoUpdateInterval{};
    float lfoFadeStep{};
    std::uint8_t lfoWaveform{};
    bool tvfFilterEnabled{};
    bool sameKeyMark{};
    bool sustained{};
    bool sostenutoHeld{};
    bool keyReleased{};
    bool pendingAdmission{};
    bool active{};
  };

  struct StateBlob {
    std::uint32_t magic{};
    std::uint16_t version{};
    std::uint16_t reserved{};
    std::uint32_t bytes{};
    double sampleRate{};
    Vsc32Profile profile{Vsc32Profile::sc88pro};
    std::uint64_t nextStartOrder{};
    std::uint64_t nextListOrder{};
    std::uint64_t voiceStealCount{};
    GsDeviceStateSnapshot state{};
    std::array<bool, 16U> sustain{};
    std::array<bool, 16U> sostenuto{};
    std::array<std::uint8_t, 16U> voiceReserve{};
    std::uint32_t controlFrame{};
    float globalFineTuneCents{};
    float globalCoarseTuneCents{};
    std::array<std::uint8_t, 2U> selectedDrumKits{};
    std::array<std::array<std::uint8_t, 128U>, 16U> nativeKeyMap{};
    std::array<std::uint16_t, 16U> nativeParameterSelect{};
    std::array<std::uint8_t, 16U> lastPortamentoNote{};
    std::array<Vsc32ControllerState, 16U> controllers{};
    std::array<ChannelIngress, 16U> channelIngress{};
    std::array<std::array<std::uint8_t, 128U>, 16U> noteOffDebt{};
    std::array<bool, 16U> polyphonic{};
    std::array<VoiceState, vsc32MaximumVoices> voices{};
    Vsc32EffectRack::State effects{};
  };

  static constexpr std::uint32_t kStateMagic = 0x41333256U; // "V32A"
  // StateBlob includes the portamento selector/source lanes and the last
  // admitted note used by the owner-style glide join. Bump the snapshot
  // version whenever those persisted lanes change so old opaque blobs fail
  // closed instead of being reinterpreted with a different layout.
  static constexpr std::uint16_t kStateVersion = 18U;

  struct Voice {
    const Vsc32PreparedBank* bank{};
    std::uint16_t sampleIndex{vsc32MissingSample};
    std::uint16_t toneIndex{vsc32MissingSample};
    std::uint8_t partialIndex{};
    std::uint8_t channel{};
    std::uint8_t note{};
    std::uint8_t pitchedNote{};
    std::uint64_t startOrder{};
    // A51EA/A5A82 insert at list NEXT. Held/released chronology records
    // CLASS ENTRY, not note admission; PREV walks increasing listOrder.
    std::uint64_t listOrder{};
    std::uint64_t groupId{};
    double phase{};
    double baseIncrement{};
    double increment{};
    // D4E10 consumes phase lanes as Q15 fixed-point values.  Keep the
    // readable double join above for pitch diagnostics, but advance/render
    // from this integer lane so interpolation is deterministic at the same
    // fractional precision as the native MMX path.
    std::uint64_t nativePhaseQ15{};
    std::uint32_t nativeIncrementQ15{};
    double partialPitchCents{};
    float pitchBaseCents{};
    float pitchRuntimeCents{};
    float pitchEnvelopeCents{};
    float pitchPortamentoCents{};
    float pitchLfoDepthCents{};
    std::array<float, 5U> pitchEnvelopeLevels{};
    std::array<std::uint16_t, 5U> pitchEnvelopeDurations{};
    std::array<float, 4U> pitchEnvelopeSteps{};
    std::uint8_t pitchEnvelopeStage{};
    std::uint16_t pitchEnvelopeTick{};
    bool pitchEnvelopeEnabled{};
    std::uint8_t portamentoSelector{};
    std::uint8_t portamentoSource{0xffU};
    bool portamentoEnabled{};
    std::uint32_t portamentoDuration{};
    float portamentoTargetCents{};
    float portamentoStepCents{};
    std::uint32_t portamentoTick{};
    float gain{};
    float envelopeLevel{1.0F};
    // ADB90 param+44 bootstrap100; B0813 copies RAW TVA runtime+74 here.
    // It is neither the post-gain target nor the per-sample gain ramp.
    float rankingScore{100.0F};
    float envelopeStep{};
    bool drumVoice{};
    std::uint8_t drumPan{64U};
    std::uint8_t drumReverbSend{127U};
    std::uint8_t drumChorusSend{127U};
    std::uint8_t drumDelaySend{127U};
    std::uint8_t drumLevel{127U};
    std::uint8_t drumAssignGroup{};
    Vsc32TvaStage tva{};
    Vsc32TvfSourceContract tvf{};
    // Immutable native lookup results prepared at note admission. Keeping
    // these scalar values on the voice avoids table walks in the render loop
    // while leaving the eventual filter-state consumer explicit.
    float tvfBaseScale{1.0F};
    float tvfVelocityModulation{};
    float tvfBaseCutoffDomain{};
    float tvfBaseVoiceDomain{};
    float tvfEnvelopeDepth{};
    float tvfLfoDepth{};
    float tvfEnvelope{};
    Vsc32TvfEnvelopeState tvfEnvelopeState{};
    bool tvfEnvelopeEnabled{};
    Vsc32NativeTvfCoefficientRampState tvfCoefficient{};
    // Native B21AD exposes the cutoff target/ramp. The bounded D4E10 packed
    // consumer uses the explicit filter-word fallback, or an admitted exact
    // owner lane when its bounded phase/history row is present.
    float tvfCutoffHz{20'000.0F};
    float tvfFilterState{};
    Vsc32NativeTvfPackedState tvfPacked{};
    Vsc32NativeTvfPackedParameters tvfPackedParameters{};
    Vsc32NativeD4E10LaneState tvfD4E10Lane{};
    bool tvfD4E10OwnerEnabled{};
    Vsc32NativeLfoState lfo{};
    std::uint16_t lfoPhaseDenominator{1U};
    std::uint16_t lfoUpdateInterval{};
    float lfoFadeStep{};
    std::uint8_t lfoWaveform{};
    bool tvfFilterEnabled{};
    bool sameKeyMark{};
    bool sustained{};
    bool sostenutoHeld{};
    bool keyReleased{};
    bool pendingAdmission{};
    bool active{};
  };

  [[nodiscard]] Voice* allocateVoice(
      std::uint8_t part, std::size_t protectedVoice = vsc32MaximumVoices) noexcept;
  [[nodiscard]] const Vsc32PreparedBank* selectBank(
      const MidiChannelState& part) const noexcept;
  // Returns false only for a malformed event that cannot be admitted to the
  // native state reducer. Unsupported-but-well-formed controller addresses
  // remain ignorable, matching the reducer contract and the owner driver's
  // permissive ingress behavior.
  [[nodiscard]] bool applyEvent(const RenderEvent& event) noexcept;
  [[nodiscard]] bool applyPartEvent(
      const RenderEvent& event, std::uint8_t part) noexcept;
  void releaseHeldVoices(std::uint8_t part) noexcept;
  void killVoiceGroup(std::uint64_t group) noexcept;
  void refreshPitch(std::uint8_t channel) noexcept;
  void refreshStaticPitch(Voice& voice) noexcept;
  void refreshVoicePitch(Voice& voice) noexcept;
  void advanceVoicePortamento(Voice& voice) noexcept;
  void releaseNote(std::uint8_t channel, std::uint8_t note) noexcept;
  void transitionVoiceRelease(Voice& voice) noexcept;
  void releaseVoiceGroup(Voice& first) noexcept;
  void beginRelease(Voice& voice) noexcept;
  void configureVoiceTva(
      Voice& voice,
      const Vsc32DefinitionTopology::ToneRecord::Partial& partial,
      std::uint8_t nativeKeyByte, std::uint8_t velocityParameter) noexcept;
  void configureVoicePitchEnvelope(
      Voice& voice,
      const Vsc32DefinitionTopology::ToneRecord::Partial& partial,
      std::uint8_t nativeKeyByte, std::uint8_t velocityParameter) noexcept;
  [[nodiscard]] bool configureVoicePrivateCallbacks(
      Voice& voice,
      const Vsc32DefinitionTopology::ToneRecord::Partial& partial,
      std::uint8_t tonePhaseSelector) noexcept;
  [[nodiscard]] Vsc32ControllerAggregates controllerAggregates(
      const Voice& voice) const noexcept;
  void advanceVoicePitchEnvelope(Voice& voice) noexcept;
  void renderFrame(float& left, float& right) noexcept;
  [[nodiscard]] float sampleAt(const Voice& voice) const noexcept;
  void advance(Voice& voice) noexcept;

  std::span<const Vsc32PreparedBank> banks_;
  double sampleRate_{};
  Vsc32Profile profile_{Vsc32Profile::sc88pro};
  std::uint32_t maximumBlockSize_{};
  std::uint32_t nativeBlockFrames_{};
  std::uint32_t controlFrame_{};
  // GS and Universal Fine overwrite the SAME native global fine lane.
  float globalFineTuneCents_{};
  float globalCoarseTuneCents_{};
  // Effect rings are prepared once on the control thread. Keeping the large
  // fixed workspaces off the instance stack avoids exhausting legacy guest
  // stacks when several instances are created for differential tests.
  std::unique_ptr<Vsc32EffectRack> effects_;
  GsDeviceState state_{};
  std::array<bool, 16U> sustain_{};
  std::array<bool, 16U> sostenuto_{};
  std::array<std::uint8_t, 16U> voiceReserve_{};
  std::array<std::uint8_t, 2U> selectedDrumKits_{};
  // FUN_001A867F maintains one mutable +0x180 key-map lane per native
  // percussion map. ADEL's GS drum-map state supplies the owner-equivalent
  // initial values at note admission; the separate NRPN/Data Entry reducer
  // remains a bounded per-channel compatibility lane.
  std::array<std::array<std::uint8_t, 128U>, 16U> nativeKeyMap_{};
  std::array<std::uint16_t, 16U> nativeParameterSelect_{};
  std::array<std::uint8_t, 16U> lastPortamentoNote_{};
  std::array<Vsc32ControllerState, 16U> controllers_{};
  std::array<ChannelIngress, 16U> channelIngress_{};
  std::array<std::array<std::uint8_t, 128U>, 16U> noteOffDebt_{};
  std::array<bool, 16U> polyphonic_{};
  std::array<Voice, vsc32MaximumVoices> voices_{};
  std::uint64_t nextStartOrder_{1U};
  std::uint64_t nextListOrder_{1U};
  std::uint64_t voiceStealCount_{};
};

} // namespace gehenna::adel::backends
