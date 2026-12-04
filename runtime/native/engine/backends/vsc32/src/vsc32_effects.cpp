#include "gehenna/adel/backends/vsc32_effects.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gehenna::adel::backends {
namespace {

std::uint32_t ringSizeForRate(const double sampleRate,
                              const std::uint32_t at11025,
                              const std::uint32_t at22050,
                              const std::uint32_t at44100) noexcept {
  if (std::abs(sampleRate - 11'025.0) < 0.5) return at11025;
  if (std::abs(sampleRate - 22'050.0) < 0.5) return at22050;
  return at44100;
}

std::uint32_t reverbTransitionFramesForRate(const double sampleRate) noexcept {
  if (std::abs(sampleRate - 11'025.0) < 0.5) return 125U;
  if (std::abs(sampleRate - 22'050.0) < 0.5) return 250U;
  return 500U;
}

float lerpRing(const std::array<float, Vsc32EffectRack::kChorusRingCapacity + 1U>& ring,
               const std::uint32_t mask, const std::uint32_t cursor,
               const float offset) noexcept {
  const auto integer = static_cast<std::uint32_t>(offset);
  const auto fraction = offset - static_cast<float>(integer);
  const auto first = (cursor + integer) & mask;
  const auto second = first + 1U;
  const auto a = ring[first];
  const auto b = ring[second];
  return a + (b - a) * fraction;
}

struct ReverbMacroRecord final {
  float filterC0;
  float filterC1;
  // Reference offsets at the owner's 32 kHz geometry boundary.  These are
  // the consumed fields of FUN_001B2680's six 0x98-byte records; the other
  // record slots are copied by the owner but are not read by CCE81/D0B6A.
  std::array<std::uint32_t, 20U> refs;
};

constexpr std::array<ReverbMacroRecord, 6U> kReverbMacroRecords{};

} // namespace

Vsc32EffectRack::Vsc32EffectRack(const double sampleRate) noexcept
  : sampleRate_(sampleRate),
    delayMask_(ringSizeForRate(sampleRate, 16'384U, 32'768U, 65'536U) - 1U),
    chorusMask_(ringSizeForRate(sampleRate, 1'024U, 2'048U, 4'096U) - 1U),
    reverbMask_(ringSizeForRate(sampleRate, 8'192U, 16'384U, 32'768U) - 1U) {
  reset();
}

void Vsc32EffectRack::snapshot(State& state) const noexcept {
  // State owns ~450 KiB of fixed delay/reverb history. Aggregate assignment
  // can materialize an equally large zero temporary on a legacy-sized stack;
  // clear the caller-owned destination in place and then overwrite every
  // scalar/ring lane below.
  std::memset(&state, 0, sizeof(state));
  state.sampleRate = sampleRate_;
  state.delayMask = delayMask_;
  state.chorusMask = chorusMask_;
  state.reverbMask = reverbMask_;
  state.delayCursor = delayCursor_;
  state.chorusCursor = chorusCursor_;
  state.reverbCursor = reverbCursor_;
  state.chorusPhase = chorusPhase_;
  state.chorusPhaseStep = chorusPhaseStep_;
  state.chorusDepth = chorusDepth_;
  state.chorusBaseDelay = chorusBaseDelay_;
  state.chorusLevel = chorusLevel_;
  state.chorusFeedback = chorusFeedback_;
  state.chorusSendReverb = chorusSendReverb_;
  state.chorusSendDelay = chorusSendDelay_;
  state.delayCenterTap = delayCenterTap_;
  state.delayLeftTap = delayLeftTap_;
  state.delayRightTap = delayRightTap_;
  state.delayCenterLevel = delayCenterLevel_;
  state.delayLeftLevel = delayLeftLevel_;
  state.delayRightLevel = delayRightLevel_;
  state.delayLevel = delayLevel_;
  state.delayFeedback = delayFeedback_;
  state.delaySendReverb = delaySendReverb_;
  state.reverbTime = reverbTime_;
  state.reverbLevel = reverbLevel_;
  state.reverbFilterC0 = reverbFilterC0_;
  state.reverbFilterC1 = reverbFilterC1_;
  state.reverbDelayLeftTap = reverbDelayLeftTap_;
  state.reverbDelayRightTap = reverbDelayRightTap_;
  state.reverbDelayFeedback = reverbDelayFeedback_;
  state.chorusDelayRaw = chorusDelayRaw_;
  state.chorusRateRaw = chorusRateRaw_;
  state.chorusDepthRaw = chorusDepthRaw_;
  state.delayCenterRaw = delayCenterRaw_;
  state.delayLeftRaw = delayLeftRaw_;
  state.delayRightRaw = delayRightRaw_;
  state.reverbMacroRaw = reverbMacroRaw_;
  state.reverbTimeRaw = reverbTimeRaw_;
  state.reverbFeedbackRaw = reverbFeedbackRaw_;
  state.reverbPendingMacro = reverbPendingMacro_;
  state.reverbPendingTime = reverbPendingTime_;
  state.reverbTransitionState = reverbTransitionState_;
  state.reverbTransitionRemaining = reverbTransitionRemaining_;
  state.reverbTransitionGain = reverbTransitionGain_;
  state.reverbTransitionStep = reverbTransitionStep_;
  state.delayRing = delayRing_;
  state.chorusRing = chorusRing_;
  state.reverbRing = reverbRing_;
  state.reverbFilterState = reverbFilterState_;
}

void Vsc32EffectRack::restore(const State& state) noexcept {
  sampleRate_ = state.sampleRate;
  delayMask_ = state.delayMask;
  chorusMask_ = state.chorusMask;
  reverbMask_ = state.reverbMask;
  delayCursor_ = state.delayCursor;
  chorusCursor_ = state.chorusCursor;
  reverbCursor_ = state.reverbCursor;
  chorusPhase_ = state.chorusPhase;
  chorusPhaseStep_ = state.chorusPhaseStep;
  chorusDepth_ = state.chorusDepth;
  chorusBaseDelay_ = state.chorusBaseDelay;
  chorusLevel_ = state.chorusLevel;
  chorusFeedback_ = state.chorusFeedback;
  chorusSendReverb_ = state.chorusSendReverb;
  chorusSendDelay_ = state.chorusSendDelay;
  delayCenterTap_ = state.delayCenterTap;
  delayLeftTap_ = state.delayLeftTap;
  delayRightTap_ = state.delayRightTap;
  delayCenterLevel_ = state.delayCenterLevel;
  delayLeftLevel_ = state.delayLeftLevel;
  delayRightLevel_ = state.delayRightLevel;
  delayLevel_ = state.delayLevel;
  delayFeedback_ = state.delayFeedback;
  delaySendReverb_ = state.delaySendReverb;
  reverbTime_ = state.reverbTime;
  reverbLevel_ = state.reverbLevel;
  reverbFilterC0_ = state.reverbFilterC0;
  reverbFilterC1_ = state.reverbFilterC1;
  reverbDelayLeftTap_ = state.reverbDelayLeftTap;
  reverbDelayRightTap_ = state.reverbDelayRightTap;
  reverbDelayFeedback_ = state.reverbDelayFeedback;
  chorusDelayRaw_ = state.chorusDelayRaw;
  chorusRateRaw_ = state.chorusRateRaw;
  chorusDepthRaw_ = state.chorusDepthRaw;
  delayCenterRaw_ = state.delayCenterRaw;
  delayLeftRaw_ = state.delayLeftRaw;
  delayRightRaw_ = state.delayRightRaw;
  reverbMacroRaw_ = state.reverbMacroRaw;
  reverbTimeRaw_ = state.reverbTimeRaw;
  reverbFeedbackRaw_ = state.reverbFeedbackRaw;
  reverbPendingMacro_ = state.reverbPendingMacro;
  reverbPendingTime_ = state.reverbPendingTime;
  reverbTransitionState_ = state.reverbTransitionState;
  reverbTransitionRemaining_ = state.reverbTransitionRemaining;
  reverbTransitionGain_ = state.reverbTransitionGain;
  reverbTransitionStep_ = state.reverbTransitionStep;
  delayRing_ = state.delayRing;
  chorusRing_ = state.chorusRing;
  reverbRing_ = state.reverbRing;
  reverbFilterState_ = state.reverbFilterState;
  refreshReverbGeometry(reverbMacroRaw_);
}

std::uint32_t Vsc32EffectRack::rateIndex() const noexcept {
  if (std::abs(sampleRate_ - 11'025.0) < 0.5) return 0U;
  if (std::abs(sampleRate_ - 22'050.0) < 0.5) return 1U;
  return 2U;
}

float Vsc32EffectRack::delayMilliseconds(const std::uint8_t index) noexcept {
  const auto r = static_cast<float>(index);
  if (index <= 19U) return 0.1F * (r + 1.0F);
  if (index <= 34U) return 2.0F + 0.2F * (r - 19.0F);
  if (index <= 44U) return 5.0F + 0.5F * (r - 34.0F);
  if (index <= 54U) return 10.0F + (r - 44.0F);
  if (index <= 69U) return 20.0F + 2.0F * (r - 54.0F);
  if (index <= 79U) return 50.0F + 5.0F * (r - 69.0F);
  if (index <= 89U) return 100.0F + 10.0F * (r - 79.0F);
  if (index <= 104U) return 200.0F + 20.0F * (r - 89.0F);
  return std::min(1'000.0F, 500.0F + 50.0F * (r - 104.0F));
}

void Vsc32EffectRack::clearChorus() noexcept {
  chorusRing_.fill(0.0F);
  chorusCursor_ = 0U;
}

void Vsc32EffectRack::clearDelay() noexcept {
  delayRing_.fill(0.0F);
  delayCursor_ = 0U;
}

void Vsc32EffectRack::clearReverb() noexcept {
  reverbRing_.fill(0.0F);
  reverbCursor_ = 0U;
  reverbFilterState_ = 0.0F;
}

void Vsc32EffectRack::reset() noexcept {
  clearChorus();
  clearDelay();
  clearReverb();
  chorusPhase_ = 0.0F;
  chorusDelayRaw_ = chorusRateRaw_ = chorusDepthRaw_ = 0xffU;
  delayCenterRaw_ = delayLeftRaw_ = delayRightRaw_ = 0xffU;
  reverbMacroRaw_ = reverbTimeRaw_ = 0xffU;
  reverbFeedbackRaw_ = 0xffU;
  reverbPendingMacro_ = reverbPendingTime_ = 0xffU;
  reverbTransitionState_ = 0U;
  reverbTransitionRemaining_ = 0U;
  reverbTransitionGain_ = 1.0F;
  reverbTransitionStep_ = 0.0F;
  reverbFilterC0_ = 0.25F;
  reverbFilterC1_ = -0.40625F;
  reverbGeometry_ = {};
  reverbDelayLeftTap_ = reverbDelayRightTap_ = 0U;
  reverbDelayFeedback_ = 0.0F;
}

void Vsc32EffectRack::updateChorus(const GsChorusState& state) noexcept {
  const auto geometryChanged = state.delay != chorusDelayRaw_ ||
                                state.rate != chorusRateRaw_ ||
                                state.depth != chorusDepthRaw_;
  if (geometryChanged) {
    clearChorus();
    chorusDelayRaw_ = state.delay;
    chorusRateRaw_ = state.rate;
    chorusDepthRaw_ = state.depth;
  }
  chorusBaseDelay_ = std::floor(static_cast<float>(state.delay) * 6.0F *
                                 static_cast<float>(sampleRate_) / 32'000.0F) + 1.0F;
  chorusDepth_ = static_cast<float>(sampleRate_) * 10.0F *
                 static_cast<float>(state.depth + 1U) / 32'000.0F;
  if (geometryChanged)
    chorusPhase_ = state.rate == 0U ? chorusDepth_ * 0.5F : -chorusDepth_;
  chorusPhaseStep_ = state.rate == 0U
    ? 0.0F
    : 2.0F * chorusDepth_ * (15.5F * static_cast<float>(state.rate) / 127.0F) /
        static_cast<float>(sampleRate_);
  chorusLevel_ = 2.0F * static_cast<float>(state.level) / 127.0F;
  chorusFeedback_ = 0.984375F * static_cast<float>(state.feedback) / 127.0F;
  chorusSendReverb_ = static_cast<float>(state.sendToReverb) / 127.0F;
  chorusSendDelay_ = static_cast<float>(state.sendToDelay) / 127.0F;
}

void Vsc32EffectRack::updateDelay(const GsDelayState& state) noexcept {
  if (state.timeCenter != delayCenterRaw_ || state.timeRatioLeft != delayLeftRaw_ ||
      state.timeRatioRight != delayRightRaw_) {
    clearDelay();
    delayCenterRaw_ = state.timeCenter;
    delayLeftRaw_ = state.timeRatioLeft;
    delayRightRaw_ = state.timeRatioRight;
  }
  const auto center = static_cast<float>(sampleRate_) *
                      delayMilliseconds(std::min<std::uint8_t>(state.timeCenter, 115U)) /
                      1'000.0F;
  delayCenterTap_ = std::trunc(center);
  delayLeftTap_ = std::min(static_cast<float>(sampleRate_),
      std::trunc(center * (static_cast<float>(state.timeRatioLeft) + 1.0F) * 0.0417F));
  delayRightTap_ = std::min(static_cast<float>(sampleRate_),
      std::trunc(center * (static_cast<float>(state.timeRatioRight) + 1.0F) * 0.0417F));
  delayCenterLevel_ = static_cast<float>(state.levelCenter) / 127.0F;
  delayLeftLevel_ = static_cast<float>(state.levelLeft) / 127.0F;
  delayRightLevel_ = static_cast<float>(state.levelRight) / 127.0F;
  delayLevel_ = static_cast<float>(state.level) / 127.0F;
  delayFeedback_ = static_cast<float>(state.feedback) * 0.015140625F - 0.969F;
  delaySendReverb_ = static_cast<float>(state.sendToReverb) / 127.0F;
}

void Vsc32EffectRack::refreshReverbGeometry(const std::uint8_t macro) noexcept {
  const auto recordIndex = std::min<std::uint8_t>(macro, 5U);
  const auto& refs = kReverbMacroRecords[recordIndex].refs;
  const auto rate = static_cast<std::uint64_t>(std::clamp(
      static_cast<long long>(std::llround(sampleRate_)), 11'025LL, 44'100LL));
  const auto scaledDelta = [&](const std::size_t from,
                               const std::size_t to) noexcept {
    const auto delta = refs[from] >= refs[to] ?
      static_cast<std::uint64_t>(refs[from] - refs[to]) : 0ULL;
    return static_cast<std::uint32_t>((delta * rate) / 32'000ULL);
  };
  const auto segment = [&](const std::size_t from,
                           const std::size_t to) noexcept {
    return std::max<std::uint32_t>(1U, scaledDelta(from, to));
  };
  const auto tap = [&](const std::size_t from,
                       const std::size_t to) noexcept {
    return refs[to] + scaledDelta(from, to);
  };

  ReverbGeometry geometry{};
  auto cursor = refs[0];
  geometry.w0 = cursor;
  cursor += segment(1U, 0U);
  geometry.r0 = cursor;
  geometry.w1 = cursor + 1U;
  cursor += segment(3U, 2U);
  geometry.r1 = cursor;
  cursor += segment(5U, 4U);
  cursor += 1U; // FUN_001B2680's next min-one segment
  cursor += segment(7U, 6U);
  geometry.w2 = cursor + 1U;
  cursor += segment(9U, 8U);
  geometry.r2 = cursor;
  geometry.a2 = cursor + 1U;
  geometry.left0 = tap(11U, 8U);
  geometry.right0 = tap(12U, 8U);
  cursor += segment(13U, 10U);
  geometry.i3 = cursor;
  geometry.w3 = cursor + 1U;
  cursor += segment(15U, 14U);
  geometry.r3 = cursor;
  geometry.a3 = cursor + 1U;
  geometry.left1 = tap(17U, 8U);
  geometry.right1 = tap(18U, 8U);
  cursor += segment(19U, 16U);
  geometry.filter = cursor;
  reverbGeometry_ = geometry;
  reverbFilterC0_ = kReverbMacroRecords[recordIndex].filterC0;
  reverbFilterC1_ = kReverbMacroRecords[recordIndex].filterC1;
}

void Vsc32EffectRack::updateReverb(const GsReverbState& state) noexcept {
  const auto geometryChanged = state.macro != reverbMacroRaw_ ||
                               state.time != reverbTimeRaw_;
  if (reverbTransitionState_ != 0U && !geometryChanged) {
    reverbPendingMacro_ = reverbPendingTime_ = 0xffU;
    reverbTransitionState_ = 0U;
    reverbTransitionRemaining_ = 0U;
    reverbTransitionGain_ = 1.0F;
    reverbTransitionStep_ = 0.0F;
  }
  if (reverbMacroRaw_ == 0xffU) {
    reverbMacroRaw_ = state.macro;
    reverbTimeRaw_ = state.time;
    reverbPendingMacro_ = reverbPendingTime_ = 0xffU;
    if (state.macro <= 5U) refreshReverbGeometry(state.macro);
  } else if (geometryChanged) {
    reverbPendingMacro_ = state.macro;
    reverbPendingTime_ = state.time;
    if (reverbTransitionState_ == 0U) {
      reverbTransitionState_ = 1U;
      reverbTransitionRemaining_ = reverbTransitionFramesForRate(sampleRate_);
      reverbTransitionGain_ = 1.0F;
      reverbTransitionStep_ = -1.0F /
        static_cast<float>(reverbTransitionRemaining_);
    }
  }
  const auto activeTime = reverbTransitionState_ == 0U ? state.time : reverbTimeRaw_;
  reverbTime_ = 1.484375F * std::min(static_cast<float>(activeTime) / 108.0F, 1.0F);
  reverbLevel_ = 2.0F * static_cast<float>(state.level) / 127.0F;
  const auto time = static_cast<float>(activeTime);
  const auto scale = static_cast<float>(sampleRate_) / 32'000.0F;
  reverbDelayLeftTap_ = static_cast<std::uint32_t>(std::max(
      0.0F, std::floor((112.0F * time + 22.0F) * scale)));
  reverbDelayRightTap_ = reverbMacroRaw_ == 7U
    ? static_cast<std::uint32_t>(std::max(
        0.0F, std::floor((56.0F * time + 22.0F) * scale)))
    : reverbDelayLeftTap_;
  reverbDelayFeedback_ = 0.742F * std::min(
      static_cast<float>(state.delayFeedback) / 95.0F, 1.0F);
  reverbFeedbackRaw_ = state.delayFeedback;
}

void Vsc32EffectRack::advanceReverbTransition() noexcept {
  if (reverbTransitionState_ == 0U || reverbTransitionRemaining_ == 0U) return;
  reverbTransitionGain_ = std::clamp(
      reverbTransitionGain_ + reverbTransitionStep_, 0.0F, 1.0F);
  --reverbTransitionRemaining_;
  if (reverbTransitionRemaining_ != 0U) return;

  clearReverb();
  reverbMacroRaw_ = reverbPendingMacro_;
  reverbTimeRaw_ = reverbPendingTime_;
  reverbPendingMacro_ = reverbPendingTime_ = 0xffU;
  if (reverbMacroRaw_ <= 5U) refreshReverbGeometry(reverbMacroRaw_);
  reverbTransitionState_ = 0U;
  reverbTransitionGain_ = 1.0F;
  reverbTransitionStep_ = 0.0F;
}

void Vsc32EffectRack::process(const float reverbInput,
                              const float chorusInput,
                              const float delayInput,
                              const MidiGlobalState& global,
                              float& left,
                              float& right) noexcept {
  updateChorus(global.chorus);
  updateDelay(global.delay);
  updateReverb(global.reverb);

  // The native SSE path exposes a one-element guard copy for the adjacent
  // fractional read at the ring boundary.
  chorusRing_[kChorusRingCapacity] = chorusRing_[0];
  const auto chorusDistance = std::abs(chorusPhase_);
  const auto chorusRightDistance = chorusDepth_ - chorusDistance;
  const auto chorusLeft = lerpRing(chorusRing_, chorusMask_, chorusCursor_,
                                   chorusBaseDelay_ + chorusDistance);
  const auto chorusRight = lerpRing(chorusRing_, chorusMask_, chorusCursor_,
                                    chorusBaseDelay_ + chorusRightDistance);
  chorusCursor_ = (chorusCursor_ - 1U) & chorusMask_;
  chorusRing_[chorusCursor_] = chorusInput + chorusRight * chorusFeedback_;
  left += chorusLeft * chorusLevel_;
  right += chorusRight * chorusLevel_;
  const auto chorusSum = chorusLeft + chorusRight;

  const auto delayCursor = (delayCursor_ - 1U) & delayMask_;
  const auto readDelay = [&](const float offset) noexcept {
    return delayRing_[(delayCursor + static_cast<std::uint32_t>(offset)) & delayMask_];
  };
  const auto center = readDelay(delayCenterTap_) * delayCenterLevel_;
  const auto delayLeft = readDelay(delayLeftTap_) * delayLeftLevel_;
  const auto delayRight = readDelay(delayRightTap_) * delayRightLevel_;
  delayRing_[delayCursor] = delayInput + chorusSum * chorusSendDelay_ +
                            readDelay(delayCenterTap_) * delayFeedback_;
  delayCursor_ = delayCursor;
  left += (center + delayLeft) * delayLevel_;
  right += (center + delayRight) * delayLevel_;

  const auto activeReverbMacro = reverbMacroRaw_;
  if (activeReverbMacro == 6U || activeReverbMacro == 7U) {
    // FUN_001CFFD0: the owner uses one mono feedback line for macros 6/7.
    // The left/full-time tap always feeds back; macro 7 only changes the
    // right return tap.  Cursor direction and ring ownership are shared with
    // the macro 0..5 diffuser network.
    const auto cursor = (reverbCursor_ - 1U) & reverbMask_;
    const auto leftTap = reverbRing_[(cursor + reverbDelayLeftTap_) & reverbMask_];
    const auto rightTap = reverbRing_[(cursor + reverbDelayRightTap_) & reverbMask_];
    left += leftTap * reverbLevel_ * reverbTransitionGain_;
    right += rightTap * reverbLevel_ * reverbTransitionGain_;
    reverbRing_[cursor] = reverbInput + leftTap * reverbDelayFeedback_;
    reverbCursor_ = cursor;
  } else if (activeReverbMacro <= 5U) {
    const auto& g = reverbGeometry_;
    const auto cursor = (reverbCursor_ - 1U) & reverbMask_;
    const auto a = reverbRing_[(cursor + g.r0) & reverbMask_];
    const auto b = reverbRing_[(cursor + g.r1) & reverbMask_];
    const auto d = reverbRing_[(cursor + g.r2) & reverbMask_];
    const auto e = reverbRing_[(cursor + g.r3) & reverbMask_];
    const auto x = 0.25F * (reverbInput + chorusSum * chorusSendReverb_ +
                            (2.0F * center + delayLeft + delayRight) * delaySendReverb_);
    const auto p0 = x - 0.5F * a;
    reverbRing_[(cursor + g.w0) & reverbMask_] = p0;
    const auto p1 = a - 0.5F * b + 0.5F * p0;
    reverbRing_[(cursor + g.w1) & reverbMask_] = p1;
    reverbFilterState_ = reverbFilterC0_ * reverbFilterState_ + reverbFilterC1_ *
      reverbRing_[(cursor + g.filter) & reverbMask_];
    const auto p2 = b - 0.5F * d + 0.5F * p1 + reverbTime_ * reverbFilterState_;
    reverbRing_[(cursor + g.w2) & reverbMask_] = p2;
    reverbRing_[(cursor + g.a2) & reverbMask_] = d + 0.5F * p2;
    const auto p3 = reverbRing_[(cursor + g.i3) & reverbMask_] -
                    0.5F * e;
    reverbRing_[(cursor + g.w3) & reverbMask_] = p3;
    reverbRing_[(cursor + g.a3) & reverbMask_] = e + 0.5F * p3;
    reverbCursor_ = cursor;
    left += (reverbRing_[(cursor + g.left0) & reverbMask_] +
             reverbRing_[(cursor + g.left1) & reverbMask_]) *
            reverbLevel_ * reverbTransitionGain_;
    right += (reverbRing_[(cursor + g.right0) & reverbMask_] +
              reverbRing_[(cursor + g.right1) & reverbMask_]) *
             reverbLevel_ * reverbTransitionGain_;
  }
  advanceReverbTransition();
  chorusPhase_ += chorusPhaseStep_;
  if (chorusDepth_ > 0.0F && chorusPhase_ >= chorusDepth_) chorusPhase_ -= 2.0F * chorusDepth_;
}

std::int16_t vsc32NativeFloatFinalizer(const float sampleQ15,
                                       const float masterGain) noexcept {
  const auto product = sampleQ15 * masterGain;
  if (product > 32'767.0F) return 32'767;
  // With the owner's masked x87 invalid-operation response, FISTP word stores
  // 0x8000 for NaN, infinities, and values below INT16_MIN. Keep the explicit
  // branch here instead of relying on an implementation-defined C++ cast.
  if (!(product >= -32'768.0F)) return std::numeric_limits<std::int16_t>::min();
  return static_cast<std::int16_t>(std::trunc(product));
}

bool vsc32NativeFloatFinalizerBlock(
    const std::span<const float> workspaceQ15,
    const std::span<std::int16_t> output,
    const std::uint32_t blockFrames,
    const float masterGain,
    const float masterGainDelta) noexcept {
  if ((blockFrames != 125U && blockFrames != 250U && blockFrames != 500U) ||
      workspaceQ15.size() != static_cast<std::size_t>(blockFrames) * 2U ||
      output.size() != static_cast<std::size_t>(blockFrames) * 2U ||
      !std::isfinite(masterGain) || !std::isfinite(masterGainDelta))
    return false;

  // The original unroll handles 25 stereo frames at a time and increments the
  // same gain after each pair. A frame-wise loop expresses the identical lane
  // contract without imposing a workspace layout or allocating on the render
  // thread.
  auto gain = masterGain;
  for (std::size_t frame = 0U; frame < blockFrames; ++frame) {
    const auto lane = frame * 2U;
    output[lane] = vsc32NativeFloatFinalizer(workspaceQ15[lane], gain);
    output[lane + 1U] = vsc32NativeFloatFinalizer(workspaceQ15[lane + 1U], gain);
    gain += masterGainDelta;
  }
  return true;
}

std::int16_t vsc32ScalarFinalizer(const float value) noexcept {
  return vsc32NativeFloatFinalizer(value * 32'767.0F, 1.0F);
}

std::int16_t vsc32NativeNoEffectMmxFinalizer(
    const std::int16_t sampleWord, const std::int16_t gainWord) noexcept {
  const auto product = static_cast<std::int32_t>(sampleWord) *
                       static_cast<std::int32_t>(gainWord);
  // PMULHW returns bits 31..16 of the signed product. Extract the bits via
  // an unsigned value so the two's-complement lane is implementation-neutral.
  const auto highWord = static_cast<std::uint16_t>(
      static_cast<std::uint32_t>(product) >> 16U);
  return static_cast<std::int16_t>(
      static_cast<std::uint16_t>(highWord << 1U));
}

} // namespace gehenna::adel::backends
