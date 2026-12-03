#pragma once

#include "gehenna/adel/midi_state.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gehenna::adel::backends {

/**
 * Scalar VSC effect workspace.  The rings are fixed-size so process() is
 * render-safe; control changes are applied lazily and clear only the affected
 * history.  The documented native recurrences are implemented for chorus,
 * delay, the owner shared reverb network and its six consumed macro records,
 * and the owner-defined reverb 6/7 delay branch. The packed x87/SSE
 * precision distinction remains a separate backend boundary.
 */
class Vsc32EffectRack final {
public:
  explicit Vsc32EffectRack(double sampleRate) noexcept;

  static constexpr std::size_t kChorusRingCapacity = 4096U;
  static constexpr std::size_t kDelayRingCapacity = 65536U;
  static constexpr std::size_t kReverbRingCapacity = 32768U;

  struct State {
    double sampleRate{};
    std::uint32_t delayMask{};
    std::uint32_t chorusMask{};
    std::uint32_t reverbMask{};
    std::uint32_t delayCursor{};
    std::uint32_t chorusCursor{};
    std::uint32_t reverbCursor{};
    float chorusPhase{};
    float chorusPhaseStep{};
    float chorusDepth{};
    float chorusBaseDelay{};
    float chorusLevel{};
    float chorusFeedback{};
    float chorusSendReverb{};
    float chorusSendDelay{};
    float delayCenterTap{};
    float delayLeftTap{};
    float delayRightTap{};
    float delayCenterLevel{};
    float delayLeftLevel{};
    float delayRightLevel{};
    float delayLevel{};
    float delayFeedback{};
    float delaySendReverb{};
    float reverbTime{};
    float reverbLevel{};
    float reverbFilterC0{0.25F};
    float reverbFilterC1{-0.40625F};
    std::uint32_t reverbDelayLeftTap{};
    std::uint32_t reverbDelayRightTap{};
    float reverbDelayFeedback{};
    std::uint8_t chorusDelayRaw{0xffU};
    std::uint8_t chorusRateRaw{0xffU};
    std::uint8_t chorusDepthRaw{0xffU};
    std::uint8_t delayCenterRaw{0xffU};
    std::uint8_t delayLeftRaw{0xffU};
    std::uint8_t delayRightRaw{0xffU};
    std::uint8_t reverbMacroRaw{0xffU};
    std::uint8_t reverbTimeRaw{0xffU};
    std::uint8_t reverbFeedbackRaw{0xffU};
    std::uint8_t reverbPendingMacro{0xffU};
    std::uint8_t reverbPendingTime{0xffU};
    std::uint8_t reverbTransitionState{};
    std::uint32_t reverbTransitionRemaining{};
    float reverbTransitionGain{1.0F};
    float reverbTransitionStep{};
    std::array<float, kDelayRingCapacity> delayRing{};
    std::array<float, kChorusRingCapacity + 1U> chorusRing{};
    std::array<float, kReverbRingCapacity> reverbRing{};
    float reverbFilterState{};
  };

  void reset() noexcept;

  /* Writes directly into caller-owned storage; State contains large rings and
   * must not be returned through a legacy thread stack. */
  void snapshot(State& state) const noexcept;
  void restore(const State& state) noexcept;

  void process(float reverbInput,
               float chorusInput,
               float delayInput,
               const MidiGlobalState& global,
               float& left,
               float& right) noexcept;

private:
  struct ReverbGeometry {
    std::uint32_t w0{};
    std::uint32_t r0{};
    std::uint32_t w1{};
    std::uint32_t r1{};
    std::uint32_t w2{};
    std::uint32_t r2{};
    std::uint32_t a2{};
    std::uint32_t i3{};
    std::uint32_t w3{};
    std::uint32_t r3{};
    std::uint32_t a3{};
    std::uint32_t filter{};
    std::uint32_t left0{};
    std::uint32_t left1{};
    std::uint32_t right0{};
    std::uint32_t right1{};
  };

  [[nodiscard]] std::uint32_t rateIndex() const noexcept;
  [[nodiscard]] static float delayMilliseconds(std::uint8_t index) noexcept;
  void updateChorus(const GsChorusState& state) noexcept;
  void updateDelay(const GsDelayState& state) noexcept;
  void updateReverb(const GsReverbState& state) noexcept;
  void refreshReverbGeometry(std::uint8_t macro) noexcept;
  void advanceReverbTransition() noexcept;
  void clearChorus() noexcept;
  void clearDelay() noexcept;
  void clearReverb() noexcept;

  double sampleRate_{};
  std::uint32_t delayMask_{};
  std::uint32_t chorusMask_{};
  std::uint32_t reverbMask_{};
  std::uint32_t delayCursor_{};
  std::uint32_t chorusCursor_{};
  std::uint32_t reverbCursor_{};
  float chorusPhase_{};
  float chorusPhaseStep_{};
  float chorusDepth_{};
  float chorusBaseDelay_{};
  float chorusLevel_{};
  float chorusFeedback_{};
  float chorusSendReverb_{};
  float chorusSendDelay_{};
  float delayCenterTap_{};
  float delayLeftTap_{};
  float delayRightTap_{};
  float delayCenterLevel_{};
  float delayLeftLevel_{};
  float delayRightLevel_{};
  float delayLevel_{};
  float delayFeedback_{};
  float delaySendReverb_{};
  float reverbTime_{};
  float reverbLevel_{};
  float reverbFilterC0_{0.25F};
  float reverbFilterC1_{-0.40625F};
  ReverbGeometry reverbGeometry_{};
  std::uint32_t reverbDelayLeftTap_{};
  std::uint32_t reverbDelayRightTap_{};
  float reverbDelayFeedback_{};
  std::uint8_t chorusDelayRaw_{0xffU};
  std::uint8_t chorusRateRaw_{0xffU};
  std::uint8_t chorusDepthRaw_{0xffU};
  std::uint8_t delayCenterRaw_{0xffU};
  std::uint8_t delayLeftRaw_{0xffU};
  std::uint8_t delayRightRaw_{0xffU};
  std::uint8_t reverbMacroRaw_{0xffU};
  std::uint8_t reverbTimeRaw_{0xffU};
  std::uint8_t reverbFeedbackRaw_{0xffU};
  std::uint8_t reverbPendingMacro_{0xffU};
  std::uint8_t reverbPendingTime_{0xffU};
  std::uint8_t reverbTransitionState_{};
  std::uint32_t reverbTransitionRemaining_{};
  float reverbTransitionGain_{1.0F};
  float reverbTransitionStep_{};
  std::array<float, kDelayRingCapacity> delayRing_{};
  std::array<float, kChorusRingCapacity + 1U> chorusRing_{};
  std::array<float, kReverbRingCapacity> reverbRing_{};
  float reverbFilterState_{};
};

/**
 * Native scalar projection of FUN_001D429F's x87 FISTP-word boundary.
 *
 * `sampleQ15` is already in the owner's signed PCM-unit domain. The owner
 * loads control word 0x0F7F (round-toward-zero), clamps only positive values
 * to 32767, and relies on the masked x87 invalid-result word (0x8000) for
 * negative overflow/non-finite values.
 */
[[nodiscard]] std::int16_t vsc32NativeFloatFinalizer(
    float sampleQ15, float masterGain) noexcept;

/**
 * Allocation-free projection of the owner's 25-frame-unrolled stereo block.
 * `workspaceQ15` and `output` are interleaved left/right lanes; the owner
 * accepts only the native 125/250/500-sample block sizes. Returns false for
 * malformed spans, unsupported block sizes, or non-finite gain controls.
 */
[[nodiscard]] bool vsc32NativeFloatFinalizerBlock(
    std::span<const float> workspaceQ15,
    std::span<std::int16_t> output,
    std::uint32_t blockFrames,
    float masterGain,
    float masterGainDelta) noexcept;

/** Compatibility adapter for the normalized ADEL float render surface. */
[[nodiscard]] std::int16_t vsc32ScalarFinalizer(float value) noexcept;

/** Exact scalar projection of FUN_001D5780's no-effect MMX lane: signed
 * PMULHW followed by a one-bit non-saturating PSLLW wrap. */
[[nodiscard]] std::int16_t vsc32NativeNoEffectMmxFinalizer(
    std::int16_t sampleWord, std::int16_t gainWord) noexcept;

} // namespace gehenna::adel::backends
