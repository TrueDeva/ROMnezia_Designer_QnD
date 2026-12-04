#pragma once

#include "gehenna/adel/midi_state.h"
#include "gehenna/adel/backends/vsc32_manual_contract.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <limits>
#include <span>
#include <type_traits>

namespace gehenna::adel::backends {

struct Vsc32DelayRingClearFrame;

// MSVC's std::isfinite is not constexpr in the language modes used by the
// legacy Windows build.  Keep the value-frame validators constexpr while
// still rejecting NaN and infinities at runtime: NaN fails the self-equality
// test and the finite-range check excludes both signed infinities.
[[nodiscard]] constexpr bool vsc32FiniteFloat(const float value) noexcept {
  return value == value && value <= std::numeric_limits<float>::max() &&
         value >= -std::numeric_limits<float>::max();
}

// Pointer-free selection coordinates used by the VSC 3.2 tone/drum resolver.
// Bank Select remains pending in MidiChannelState until Program Change latches
// this value; no owner-bank pointer or filename crosses the ADEL boundary.
struct Vsc32ProgramSelection {
  std::uint8_t bankMsb{};
  std::uint8_t bankLsb{};
  std::uint8_t program{};
  GsToneMap toneMap{GsToneMap::sc88};
  bool drumPart{};

  [[nodiscard]] constexpr std::uint32_t bankNumber() const noexcept {
    return static_cast<std::uint32_t>(bankMsb) * 128U + bankLsb;
  }
  [[nodiscard]] constexpr std::uint32_t effectiveBankNumber() const noexcept {
    return static_cast<std::uint32_t>(bankMsb) * 128U;
  }
  [[nodiscard]] constexpr bool valid() const noexcept {
    return bankMsb < 128 && bankLsb < 128 && program < 128 &&
           static_cast<std::uint8_t>(toneMap) <=
               static_cast<std::uint8_t>(GsToneMap::sc8820);
  }
};

// Program resolution is a stateful boundary: Bank Select bytes stay pending
// until Program Change, and a drum part rejects the documented extended bank
// range (129..16383).  The immutable owner catalog is consulted only after
// these guards and the selected GS tone map have been resolved.
struct Vsc32ProgramResolutionContract {
  static constexpr std::uint16_t drumBankExclusionStart = 129U;
  static constexpr std::uint16_t maximumBankNumber = 16'383U;

  bool pendingBankLatchedOnProgramChange{true};
  // VSC receives Bank Select LSB for wire compatibility but handles it as
  // 00H during program selection. The raw pending byte remains observable in
  // state/value projections for diagnostics.
  bool bankSelectLsbForcedZero{true};
  bool drumExtendedBanksRejected{true};
  bool selectedToneMapResolvedBeforeCatalogLookup{true};
  bool unresolvedSelectionReported{true};
  bool nativeResolverImplemented{true};
  bool effectiveBankRespectsReceiveMask{true};
  bool rejectedSelectionPreservesActiveTone{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return drumBankExclusionStart == 129U && maximumBankNumber == 16'383U &&
            pendingBankLatchedOnProgramChange && bankSelectLsbForcedZero &&
           drumExtendedBanksRejected &&
           selectedToneMapResolvedBeforeCatalogLookup &&
           unresolvedSelectionReported && nativeResolverImplemented &&
           effectiveBankRespectsReceiveMask &&
           rejectedSelectionPreservesActiveTone;
  }

  [[nodiscard]] constexpr bool accepts(
      const Vsc32ProgramSelection& selection) const noexcept {
    return valid() && selection.valid() &&
           (!selection.drumPart ||
            selection.effectiveBankNumber() < drumBankExclusionStart);
  }
};

// The reducer owns the authoritative Program Change acceptance decision.  A
// delegated renderer must consume the same decision rather than forwarding a
// raw Program Change that the VSC drum-bank guard rejected.  The guard is
// value-only and uses the effective bank coordinate (Bank Select LSB is 00H).
struct Vsc32ProgramDelegationContract {
  bool reducerDecisionConsumed{true};
  bool rejectedDrumProgramChangeSuppressed{true};
  bool melodicProgramChangePreserved{true};
  bool effectiveBankUsed{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return reducerDecisionConsumed && rejectedDrumProgramChangeSuppressed &&
           melodicProgramChangePreserved && effectiveBankUsed &&
           allocationFree;
  }
};

// VSC accepts Bank Select LSB on the wire but documents that it is handled as
// 00H. Keep the diagnostic/wire byte separate from the effective state byte so
// the shared reducer cannot accidentally use a nonzero LSB for drum guards,
// map selection, or active-tone publication.
struct Vsc32BankSelectionProjectionContract {
  bool rawLsbRetainedForEvidence{true};
  bool effectiveLsbForcedZero{true};
  bool activeToneUsesEffectiveLsb{true};
  bool drumGuardUsesEffectiveBank{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return rawLsbRetainedForEvidence && effectiveLsbForcedZero &&
           activeToneUsesEffectiveLsb && drumGuardUsesEffectiveBank &&
           allocationFree;
  }
};

enum class Vsc32ProgramResolutionStatus : std::uint8_t {
  resolved,
  bankZeroFallback,
  unresolved,
  rejected,
};

// Pointer-free catalog row supplied by an off-thread prepared model.  The
// patch index is an opaque prepared-model ordinal; no owner pointer or media
// handle crosses the ADEL boundary.
struct Vsc32ProgramCatalogEntry {
  Vsc32ProgramSelection selection{};
  std::uint16_t patchIndex{0xffffU};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return selection.valid() && patchIndex != 0xffffU;
  }
};

struct Vsc32ProgramResolutionResult {
  static constexpr std::uint16_t noCatalogIndex = 0xffffU;

  Vsc32ProgramResolutionStatus status{
      Vsc32ProgramResolutionStatus::unresolved};
  std::uint16_t catalogIndex{noCatalogIndex};
  Vsc32ProgramSelection requested{};
  Vsc32ProgramSelection resolved{};
  std::uint16_t patchIndex{noCatalogIndex};
  bool bankLsbNormalized{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto statusValid = static_cast<std::uint8_t>(status) <=
        static_cast<std::uint8_t>(Vsc32ProgramResolutionStatus::rejected);
    if (!statusValid || !requested.valid()) return false;
    if (status == Vsc32ProgramResolutionStatus::resolved ||
        status == Vsc32ProgramResolutionStatus::bankZeroFallback)
      return catalogIndex != noCatalogIndex && patchIndex != noCatalogIndex &&
             resolved.valid();
    return catalogIndex == noCatalogIndex && patchIndex == noCatalogIndex;
  }
};

// Allocation-free program lookup over a prepared catalog.  Exact coordinates
// win; when the selected bank has no row, VSC's documented dry-path fallback
// to bank zero is represented explicitly.  A missing row is a valid,
// reportable outcome rather than an invented patch.
class Vsc32ProgramResolver final {
public:
  [[nodiscard]] static Vsc32ProgramResolutionResult resolve(
      const Vsc32ProgramResolutionContract& contract,
      const Vsc32ProgramSelection& requested,
      const std::span<const Vsc32ProgramCatalogEntry> catalog) noexcept {
    Vsc32ProgramResolutionResult result;
    result.requested = requested;
    if (!contract.valid() || !requested.valid() ||
        !contract.accepts(requested)) {
      result.status = Vsc32ProgramResolutionStatus::rejected;
      return result;
    }
    const auto match = [&catalog](const Vsc32ProgramSelection& selection) {
      for (std::size_t index = 0U; index < catalog.size(); ++index) {
        const auto& entry = catalog[index];
        if (entry.valid() && entry.selection.bankMsb == selection.bankMsb &&
            entry.selection.bankLsb == selection.bankLsb &&
            entry.selection.program == selection.program &&
            entry.selection.toneMap == selection.toneMap &&
            entry.selection.drumPart == selection.drumPart)
          return index;
      }
      return catalog.size();
    };
    // The manual documents that the received LSB is handled as 00H. Keep the
    // caller's pending byte in `requested` for evidence, but normalize the
    // coordinate before catalog lookup and fallback decisions.
    auto effective = requested;
    result.bankLsbNormalized = effective.bankLsb != 0U;
    effective.bankLsb = 0U;
    auto index = match(effective);
    if (index != catalog.size()) {
      result.status = Vsc32ProgramResolutionStatus::resolved;
    } else if (effective.effectiveBankNumber() != 0U) {
      auto fallback = effective;
      fallback.bankMsb = 0U;
      fallback.bankLsb = 0U;
      index = match(fallback);
      if (index != catalog.size()) {
        result.status = Vsc32ProgramResolutionStatus::bankZeroFallback;
        result.resolved = catalog[index].selection;
      }
    }
    if (index == catalog.size()) {
      result.status = Vsc32ProgramResolutionStatus::unresolved;
      return result;
    }
    result.catalogIndex = static_cast<std::uint16_t>(index);
    result.patchIndex = catalog[index].patchIndex;
    if (result.status == Vsc32ProgramResolutionStatus::resolved)
      result.resolved = catalog[index].selection;
    return result;
  }
};

struct Vsc32SampleDescriptor {
  std::uint32_t pcmOffset{};
  std::uint32_t sampleLength{};
  std::uint32_t loopStart{};
  std::uint32_t loopEnd{};
  std::uint8_t rootKey{60};
  std::int16_t initialTuningTenthsCent{};
  std::int8_t fineVolume{};
  bool looped{};

  [[nodiscard]] constexpr bool valid(std::size_t pcmBytes) const noexcept {
    if (sampleLength == 0 || rootKey >= 128 || pcmOffset > pcmBytes ||
        sampleLength > pcmBytes - pcmOffset)
      return false;
    if (!looped) return loopStart == 0 && loopEnd == 0;
    return loopStart < loopEnd && loopEnd <= sampleLength;
  }
};

enum class Vsc32SampleResolutionStatus : std::uint8_t {
  invalid,
  unresolved,
  resolved,
};

struct Vsc32SampleResolutionContract {
  bool descriptorIndexBounded{true};
  bool pcmGeometryValidated{true};
  bool unresolvedReported{true};
  bool ownerWaveformExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return descriptorIndexBounded && pcmGeometryValidated &&
           unresolvedReported && ownerWaveformExternal && allocationFree;
  }
};

struct Vsc32SampleResolutionResult {
  static constexpr std::uint16_t noDescriptor = 0xffffU;

  Vsc32SampleResolutionStatus status{Vsc32SampleResolutionStatus::invalid};
  std::uint16_t requestedIndex{};
  std::uint16_t descriptorIndex{noDescriptor};
  Vsc32SampleDescriptor descriptor{};

  [[nodiscard]] constexpr bool valid(const std::size_t pcmBytes) const noexcept {
    if (static_cast<std::uint8_t>(status) >
        static_cast<std::uint8_t>(Vsc32SampleResolutionStatus::resolved))
      return false;
    if (status == Vsc32SampleResolutionStatus::unresolved)
      return descriptorIndex == noDescriptor;
    return status == Vsc32SampleResolutionStatus::resolved &&
           descriptorIndex != noDescriptor && descriptor.valid(pcmBytes);
  }
};

// Allocation-free descriptor lookup over immutable prepared metadata. An
// out-of-range ordinal is a valid unresolved result; a present descriptor
// with bad PCM geometry is rejected rather than normalized or silently fixed.
class Vsc32SampleResolver final {
public:
  [[nodiscard]] static Vsc32SampleResolutionResult resolve(
      const std::uint16_t descriptorIndex,
      const std::span<const Vsc32SampleDescriptor> descriptors,
      const std::size_t pcmBytes) noexcept {
    Vsc32SampleResolutionResult result;
    result.requestedIndex = descriptorIndex;
    if (pcmBytes == 0U || descriptors.size() >
                              Vsc32SampleResolutionResult::noDescriptor)
      return result;
    if (descriptorIndex >= descriptors.size()) {
      result.status = Vsc32SampleResolutionStatus::unresolved;
      return result;
    }
    const auto& descriptor = descriptors[descriptorIndex];
    if (!descriptor.valid(pcmBytes)) return result;
    result.status = Vsc32SampleResolutionStatus::resolved;
    result.descriptorIndex = descriptorIndex;
    result.descriptor = descriptor;
    return result;
  }
};

// The VSC voice path has five time segments around a four-level TVA/TVF
// envelope: attack 1, attack 2, decay 1, decay 2/sustain, and release.  The
// raw owner lookup/curve tables remain external; this value contract records
// the phase topology and the normalized prepared values that may cross ADEL.
enum class Vsc32EnvelopePhase : std::uint8_t {
  idle,
  attack1,
  attack2,
  decay1,
  decay2,
  sustain,
  release,
};

struct Vsc32EnvelopeContract {
  static constexpr std::size_t stageCount = 5U;
  static constexpr std::size_t levelCount = 4U;

  std::array<float, levelCount> levelTargets{1.0F, 1.0F, 1.0F, 1.0F};
  std::array<double, stageCount> stageSeconds{};
  std::array<bool, stageCount> exponential{true, true, true, true, true};
  Vsc32EnvelopePhase noteOnPhase{Vsc32EnvelopePhase::attack1};
  Vsc32EnvelopePhase sustainPhase{Vsc32EnvelopePhase::decay2};
  Vsc32EnvelopePhase noteOffPhase{Vsc32EnvelopePhase::release};
  bool zeroDurationStagesAdvance{true};
  bool noteOffStartsRelease{true};
  bool nativeStateMachineImplemented{true};
  bool exactOwnerCurveTablesAvailable{false};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto validPhase = [](const Vsc32EnvelopePhase phase) noexcept {
      return static_cast<std::uint8_t>(phase) <=
          static_cast<std::uint8_t>(Vsc32EnvelopePhase::release);
    };
    for (const auto level : levelTargets)
      if (!(level >= 0.0F && level <= 1.0F)) return false;
    for (const auto seconds : stageSeconds)
      if (!(seconds >= 0.0 && seconds <= 600.0)) return false;
    return validPhase(noteOnPhase) && validPhase(sustainPhase) &&
           validPhase(noteOffPhase) && noteOnPhase != Vsc32EnvelopePhase::idle &&
           sustainPhase == Vsc32EnvelopePhase::decay2 &&
           noteOffPhase == Vsc32EnvelopePhase::release &&
           zeroDurationStagesAdvance && noteOffStartsRelease &&
           nativeStateMachineImplemented;
  }
};

// Transient caller-owned curve views for the five envelope stages.  The spans
// are consumed only during advance(); the realtime state stores no pointers or
// owner table handles. An empty stage view selects the deterministic fallback
// curve already defined by Vsc32EnvelopeState.
struct Vsc32EnvelopeCurveInput {
  std::array<std::span<const float>, Vsc32EnvelopeContract::stageCount>
      stageCurves{};

  [[nodiscard]] bool valid() const noexcept {
    for (const auto curve : stageCurves) {
      if (curve.size() > 256U) return false;
      for (const auto value : curve)
        if (!std::isfinite(value) || value < 0.0F || value > 1.0F)
          return false;
    }
    return true;
  }
};

struct Vsc32EnvelopeCurveStateJoinContract {
  bool stageCurvesAccepted{true};
  bool activeStageSelected{true};
  bool fallbackWhenUnbound{true};
  bool transientViewsOnly{true};
  bool ownerCurveTablesExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return stageCurvesAccepted && activeStageSelected &&
           fallbackWhenUnbound && transientViewsOnly &&
           ownerCurveTablesExternal && allocationFree;
  }
};

// Allocation-free VSC32 envelope state.  The owner curve tables are still an
// evidence-bound input, so exponential stages use a deterministic fallback
// curve while preserving the documented topology and timing semantics.
class Vsc32EnvelopeState final {
public:
  [[nodiscard]] bool start(const Vsc32EnvelopeContract& contract) noexcept {
    if (!contract.valid()) return false;
    contract_ = contract;
    phase_ = contract_.noteOnPhase;
    elapsedSeconds_ = 0.0;
    currentLevel_ = 0.0F;
    stageStartLevel_ = 0.0F;
    stageTargetLevel_ = targetForPhase(phase_);
    active_ = true;
    settleZeroDurationStages();
    return active_;
  }

  void stop() noexcept {
    phase_ = Vsc32EnvelopePhase::idle;
    elapsedSeconds_ = 0.0;
    currentLevel_ = 0.0F;
    stageStartLevel_ = 0.0F;
    stageTargetLevel_ = 0.0F;
    active_ = false;
  }

  [[nodiscard]] bool noteOff() noexcept {
    if (!active_) return false;
    if (phase_ != Vsc32EnvelopePhase::release) {
      phase_ = Vsc32EnvelopePhase::release;
      elapsedSeconds_ = 0.0;
      stageStartLevel_ = currentLevel_;
      stageTargetLevel_ = 0.0F;
      settleZeroDurationStages();
    }
    return true;
  }

  [[nodiscard]] bool advance(const double seconds) noexcept {
    return advance(seconds, Vsc32EnvelopeCurveInput{});
  }

  // Advance using optional caller-owned per-stage curves.  A view is selected
  // from the current phase for every recurrence step, so one call that spans
  // a stage boundary cannot accidentally reuse the prior stage's curve.
  [[nodiscard]] bool advance(
      const double seconds, const Vsc32EnvelopeCurveInput& curves) noexcept {
    if (!active_ || !std::isfinite(seconds) || seconds < 0.0 ||
        !curves.valid())
      return false;
    auto remaining = seconds;
    for (std::size_t guard = 0U; guard < 16U && active_; ++guard) {
      if (phase_ == Vsc32EnvelopePhase::sustain) {
        currentLevel_ = stageTargetLevel_;
        break;
      }
      const auto duration = stageDuration();
      if (duration <= 0.0) {
        currentLevel_ = stageTargetLevel_;
        advanceStage();
        continue;
      }
      const auto available = duration - elapsedSeconds_;
      const auto step = remaining < available ? remaining : available;
      elapsedSeconds_ += step;
      const auto fraction = static_cast<float>(
          std::clamp(elapsedSeconds_ / duration, 0.0, 1.0));
      const auto stage = stageIndex();
      const auto externalCurve = curves.stageCurves[stage];
      float curve = 0.0F;
      if (!externalCurve.empty()) {
        const auto position = fraction *
            static_cast<float>(externalCurve.size() - 1U);
        const auto lower = static_cast<std::size_t>(position);
        const auto upper = std::min(lower + 1U, externalCurve.size() - 1U);
        const auto local = position - static_cast<float>(lower);
        curve = externalCurve[lower] +
            (externalCurve[upper] - externalCurve[lower]) * local;
      } else {
        curve = contract_.exponential[stage]
            ? (1.0F - std::exp(-8.0F * fraction)) /
                  (1.0F - std::exp(-8.0F))
            : fraction;
      }
      if (!std::isfinite(curve) || curve < 0.0F || curve > 1.0F)
        return false;
      currentLevel_ = stageStartLevel_ +
          (stageTargetLevel_ - stageStartLevel_) * curve;
      remaining -= step;
      if (elapsedSeconds_ + 1.0e-12 < duration) break;
      currentLevel_ = stageTargetLevel_;
      advanceStage();
      if (remaining <= 0.0) break;
    }
    return true;
  }

  [[nodiscard]] bool active() const noexcept { return active_; }
  [[nodiscard]] Vsc32EnvelopePhase phase() const noexcept { return phase_; }
  [[nodiscard]] float level() const noexcept { return currentLevel_; }

private:
  [[nodiscard]] std::size_t stageIndex() const noexcept {
    switch (phase_) {
      case Vsc32EnvelopePhase::attack1: return 0U;
      case Vsc32EnvelopePhase::attack2: return 1U;
      case Vsc32EnvelopePhase::decay1: return 2U;
      case Vsc32EnvelopePhase::decay2: return 3U;
      case Vsc32EnvelopePhase::release: return 4U;
      case Vsc32EnvelopePhase::idle:
      case Vsc32EnvelopePhase::sustain: return 0U;
    }
    return 0U;
  }

  [[nodiscard]] double stageDuration() const noexcept {
    return contract_.stageSeconds[stageIndex()];
  }

  [[nodiscard]] float targetForPhase(const Vsc32EnvelopePhase phase) const noexcept {
    switch (phase) {
      case Vsc32EnvelopePhase::attack1: return contract_.levelTargets[0];
      case Vsc32EnvelopePhase::attack2: return contract_.levelTargets[1];
      case Vsc32EnvelopePhase::decay1: return contract_.levelTargets[2];
      case Vsc32EnvelopePhase::decay2:
      case Vsc32EnvelopePhase::sustain: return contract_.levelTargets[3];
      case Vsc32EnvelopePhase::release:
      case Vsc32EnvelopePhase::idle: return 0.0F;
    }
    return 0.0F;
  }

  void advanceStage() noexcept {
    switch (phase_) {
      case Vsc32EnvelopePhase::attack1:
        phase_ = Vsc32EnvelopePhase::attack2;
        stageTargetLevel_ = contract_.levelTargets[1];
        break;
      case Vsc32EnvelopePhase::attack2:
        phase_ = Vsc32EnvelopePhase::decay1;
        stageTargetLevel_ = contract_.levelTargets[2];
        break;
      case Vsc32EnvelopePhase::decay1:
        phase_ = Vsc32EnvelopePhase::decay2;
        stageTargetLevel_ = contract_.levelTargets[3];
        break;
      case Vsc32EnvelopePhase::decay2:
        phase_ = Vsc32EnvelopePhase::sustain;
        stageTargetLevel_ = contract_.levelTargets[3];
        break;
      case Vsc32EnvelopePhase::release:
        stop();
        return;
      case Vsc32EnvelopePhase::idle:
      case Vsc32EnvelopePhase::sustain:
        return;
    }
    stageStartLevel_ = currentLevel_;
    elapsedSeconds_ = 0.0;
  }

  void settleZeroDurationStages() noexcept {
    for (std::size_t guard = 0U; guard < 16U && active_; ++guard) {
      if (phase_ == Vsc32EnvelopePhase::sustain) {
        currentLevel_ = stageTargetLevel_;
        return;
      }
      if (stageDuration() > 0.0)
        return;
      currentLevel_ = stageTargetLevel_;
      advanceStage();
    }
  }

  Vsc32EnvelopeContract contract_{};
  Vsc32EnvelopePhase phase_{Vsc32EnvelopePhase::idle};
  double elapsedSeconds_{};
  float currentLevel_{};
  float stageStartLevel_{};
  float stageTargetLevel_{};
  bool active_{};
};

// Scalar TVF target/ramp boundary recovered from the VSC32 voice workspace.
// The caller supplies the already-converted float/fixed targets; this type
// applies the documented sample-rate/mode caps and per-block recurrence while
// keeping the owner table conversion and filter coefficient law external.
struct Vsc32TvfRecurrenceContract {
  bool sampleRateModeCaps{true};
  bool floatAndFixedTargets{true};
  bool negativeFixedTargetClamped{true};
  bool blockStepRecurrence{true};
  bool fixedTargetConversionExternal{true};
  bool filterCoefficientExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return sampleRateModeCaps && floatAndFixedTargets &&
           negativeFixedTargetClamped && blockStepRecurrence &&
           fixedTargetConversionExternal && filterCoefficientExternal &&
           allocationFree;
  }
};

struct Vsc32TvfRecurrenceInput {
  float previousTarget{};
  float target{};
  std::int32_t previousFixed{};
  std::int32_t targetFixed{};
  std::uint32_t blockFrames{};
  Vsc32SampleRate sampleRate{Vsc32SampleRate::hz22050};
  std::uint8_t mode{};

  [[nodiscard]] bool valid() const noexcept {
    return std::isfinite(previousTarget) && std::isfinite(target) &&
           previousTarget >= 0.0F && target >= 0.0F && blockFrames != 0U &&
           mode <= 1U &&
           (sampleRate == Vsc32SampleRate::hz11025 ||
            sampleRate == Vsc32SampleRate::hz22050 ||
            sampleRate == Vsc32SampleRate::hz44100);
  }
};

struct Vsc32TvfRecurrenceFrame {
  float target{};
  float floatStep{};
  std::int32_t targetFixed{};
  std::int32_t fixedStep{};
  float cap{};
  Vsc32SampleRate sampleRate{Vsc32SampleRate::hz22050};
  std::uint8_t mode{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && std::isfinite(target) && std::isfinite(floatStep) &&
           std::isfinite(cap) && target >= 0.0F && target <= cap &&
           cap > 0.0F && targetFixed >= 0 && targetFixed <= 0x7fff &&
           mode <= 1U &&
           (sampleRate == Vsc32SampleRate::hz11025 ||
            sampleRate == Vsc32SampleRate::hz22050 ||
            sampleRate == Vsc32SampleRate::hz44100);
  }
};

class Vsc32TvfRecurrence final {
public:
  [[nodiscard]] static constexpr float targetCap(
      const Vsc32SampleRate sampleRate, const std::uint8_t mode) noexcept {
    if (mode > 1U) return 0.0F;
    switch (sampleRate) {
      case Vsc32SampleRate::hz11025: return mode == 0U ? 1250.0F : 500.0F;
      case Vsc32SampleRate::hz22050: return mode == 0U ? 3500.0F : 1000.0F;
      case Vsc32SampleRate::hz44100: return mode == 0U ? 7000.0F : 2000.0F;
    }
    return 0.0F;
  }

  [[nodiscard]] static Vsc32TvfRecurrenceFrame resolve(
      const Vsc32TvfRecurrenceInput& input) noexcept {
    Vsc32TvfRecurrenceFrame result;
    result.sampleRate = input.sampleRate;
    result.mode = input.mode;
    result.cap = targetCap(input.sampleRate, input.mode);
    if (!input.valid() || result.cap <= 0.0F) return result;
    const auto capped = [cap = result.cap](const float value) noexcept {
      return std::clamp(value, 0.0F, cap);
    };
    const auto previous = capped(input.previousTarget);
    result.target = capped(input.target);
    result.targetFixed = std::clamp(input.targetFixed, 0, 0x7fff);
    const auto previousFixed = std::clamp(input.previousFixed, 0, 0x7fff);
    const auto frames = static_cast<float>(input.blockFrames);
    result.floatStep = (previous - result.target) / frames;
    const auto frameCount = static_cast<std::int64_t>(input.blockFrames);
    result.fixedStep = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(previousFixed) - result.targetFixed) /
        frameCount);
    result.resolved = std::isfinite(result.floatStep);
    return result;
  }
};

// Scalar voice TVF/filter-step boundary recovered from FUN_001B1BD5.  The
// owner advances one of five stages, optionally applies the recovered tenth-
// power curve branch, projects the finite filter target, and derives float /
// fixed per-sample deltas.  Curve tables, coefficient provenance, and the
// delegated filter recurrence remain caller-owned.
struct Vsc32TvfFilterStepContract {
  static constexpr std::uint8_t stageCount = 5U;
  static constexpr std::uint8_t terminalStage = stageCount;
  static constexpr std::uint8_t curvePower = 10U;

  bool stageProgressionBound{true};
  bool zeroDurationAdvanceBound{true};
  bool curveMaskBranchBound{true};
  bool curvePowerBound{true};
  bool fixedTargetProjectionBound{true};
  bool sampleRateStepBound{true};
  bool ownerCurveExternal{true};
  bool filterCoefficientExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return stageCount == 5U && terminalStage == stageCount &&
           curvePower == 10U && stageProgressionBound &&
           zeroDurationAdvanceBound && curveMaskBranchBound &&
           curvePowerBound && fixedTargetProjectionBound &&
           sampleRateStepBound && ownerCurveExternal &&
           filterCoefficientExternal && allocationFree;
  }
};

struct Vsc32TvfFilterStepInput {
  std::uint8_t stage{};
  std::uint16_t elapsedSamples{};
  std::uint16_t stageDuration{};
  std::uint32_t curveMask{};
  bool active{true};
  float currentTarget{};
  float linearStep{};
  float curveRate{};
  float curveWeight{};
  float stageTarget{};
  float nextStageTarget{};
  float terminalTarget{};
  float outputScale{1.0F};
  float fixedScale{32767.0F};
  float previousFloatTarget{};
  std::int32_t previousFixedTarget{};
  std::uint32_t sampleRate{};

  [[nodiscard]] bool valid() const noexcept {
    return stage <= Vsc32TvfFilterStepContract::terminalStage &&
           (!active || stage < Vsc32TvfFilterStepContract::terminalStage) &&
           elapsedSamples <= stageDuration &&
           std::isfinite(currentTarget) && currentTarget >= 0.0F &&
           std::isfinite(linearStep) && std::isfinite(curveRate) &&
           curveRate >= 0.0F && std::isfinite(curveWeight) &&
           std::isfinite(stageTarget) && stageTarget >= 0.0F &&
           std::isfinite(nextStageTarget) && nextStageTarget >= 0.0F &&
           std::isfinite(terminalTarget) && terminalTarget >= 0.0F &&
           std::isfinite(outputScale) && outputScale >= 0.0F &&
           std::isfinite(fixedScale) && fixedScale > 0.0F &&
           std::isfinite(previousFloatTarget) &&
           previousFloatTarget >= 0.0F && previousFixedTarget >= 0 &&
           previousFixedTarget <= 0x7fff && sampleRate != 0U &&
           sampleRate <= static_cast<std::uint32_t>(
                              std::numeric_limits<std::int32_t>::max());
  }
};

struct Vsc32TvfFilterStepFrame {
  std::uint8_t stage{};
  std::uint8_t nextStage{};
  std::uint16_t elapsedSamples{};
  std::uint16_t nextElapsedSamples{};
  std::uint32_t sampleRate{};
  float target{};
  float output{};
  float floatStep{};
  std::int32_t fixedTarget{};
  std::int32_t fixedStep{};
  bool active{};
  bool stageAdvanced{};
  bool curveApplied{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && stage <= Vsc32TvfFilterStepContract::terminalStage &&
           nextStage <= Vsc32TvfFilterStepContract::terminalStage &&
           elapsedSamples <= std::numeric_limits<std::uint16_t>::max() &&
           nextElapsedSamples <= std::numeric_limits<std::uint16_t>::max() &&
           sampleRate != 0U && std::isfinite(target) && target >= 0.0F &&
           std::isfinite(output) && output >= 0.0F &&
           std::isfinite(floatStep) && fixedTarget >= 0 &&
           fixedTarget <= 0x7fff && fixedStep <= 0x7fff &&
           fixedStep >= -0x7fff &&
           (!active || nextStage < Vsc32TvfFilterStepContract::terminalStage);
  }
};

class Vsc32TvfFilterStep final {
public:
  [[nodiscard]] static Vsc32TvfFilterStepFrame resolve(
      const Vsc32TvfFilterStepInput& input) noexcept {
    Vsc32TvfFilterStepFrame result;
    result.stage = input.stage;
    result.nextStage = input.stage;
    result.elapsedSamples = input.elapsedSamples;
    result.nextElapsedSamples = input.elapsedSamples;
    result.sampleRate = input.sampleRate;
    if (!input.valid()) return result;

    auto target = input.currentTarget;
    auto active = input.active;
    auto nextStage = input.stage;
    auto nextElapsed = input.elapsedSamples;
    bool stageAdvanced = false;
    bool curveApplied = false;
    if (active && input.elapsedSamples == input.stageDuration) {
      stageAdvanced = true;
      nextStage = static_cast<std::uint8_t>(input.stage + 1U);
      nextElapsed = 0U;
      if (nextStage >= Vsc32TvfFilterStepContract::terminalStage) {
        active = false;
        target = input.terminalTarget;
      } else if (nextStage ==
                     Vsc32TvfFilterStepContract::terminalStage - 1U &&
                 input.nextStageTarget == 0.0F) {
        active = false;
        target = input.terminalTarget;
      } else {
        target = input.nextStageTarget;
      }
    } else if (active && input.stage < Vsc32TvfFilterStepContract::stageCount) {
      nextElapsed = static_cast<std::uint16_t>(input.elapsedSamples + 1U);
      const auto curveBit =
          (input.curveMask & (std::uint32_t{1U} << input.stage)) != 0U;
      if (!curveBit) {
        target = input.currentTarget + input.linearStep;
      } else {
        curveApplied = true;
        const auto residual =
            1.0F - static_cast<float>(input.elapsedSamples + 1U) *
                        input.curveRate;
        auto power = residual;
        for (std::uint8_t powerIndex = 1U;
             powerIndex < Vsc32TvfFilterStepContract::curvePower;
             ++powerIndex)
          power *= residual;
        target = input.stageTarget + (1.0F - power) * input.curveWeight;
      }
    }
    if (!std::isfinite(target) || target < 0.0F) return result;
    const auto output = target * input.outputScale;
    if (!std::isfinite(output) || output < 0.0F) return result;
    const auto scaled = output * input.fixedScale;
    if (!std::isfinite(scaled)) return result;
    const auto fixedTarget = static_cast<std::int32_t>(std::clamp(
        scaled, 0.0F, static_cast<float>(0x7fff)));
    const auto sampleRate = static_cast<float>(input.sampleRate);
    const auto floatStep =
        (input.previousFloatTarget - output) / sampleRate;
    const auto fixedStep =
        (input.previousFixedTarget - fixedTarget) /
        static_cast<std::int32_t>(input.sampleRate);
    if (!std::isfinite(floatStep)) return result;
    result.nextStage = nextStage;
    result.nextElapsedSamples = nextElapsed;
    result.target = target;
    result.output = output;
    result.floatStep = floatStep;
    result.fixedTarget = fixedTarget;
    result.fixedStep = fixedStep;
    result.active = active;
    result.stageAdvanced = stageAdvanced;
    result.curveApplied = curveApplied;
    result.resolved = true;
    return result;
  }
};

// Evidence-backed TVA lookup recovered from the A7260 VSC32 function at RVA
// 0x1A7260.  The owner keeps a 256-entry selector table and a 256-entry curve
// table; neither table is embedded here.  This boundary reproduces the
// observed key-follow/controller index calculation, clamping, table lookup,
// and 22.05-kHz fixed scaling while preserving the owner payload externally.
struct Vsc32TvaLookupContract {
  static constexpr std::size_t tableCount = 256U;
  bool keyFollowIndexed{true};
  bool controllerBipolar{true};
  bool curveIndexClamped{true};
  bool selectorTableForwarded{true};
  bool curveTableForwarded{true};
  bool fixedSampleScaling{true};
  bool ownerTablesExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return tableCount == 256U && keyFollowIndexed && controllerBipolar &&
           curveIndexClamped && selectorTableForwarded &&
           curveTableForwarded && fixedSampleScaling && ownerTablesExternal &&
           allocationFree;
  }
};

struct Vsc32TvaLookupTableView {
  std::span<const std::uint16_t> selectorTable{};
  std::span<const float> curveTable{};

  [[nodiscard]] bool valid() const noexcept {
    if (selectorTable.size() < Vsc32TvaLookupContract::tableCount ||
        curveTable.size() < Vsc32TvaLookupContract::tableCount)
      return false;
    for (const auto value : curveTable.first(Vsc32TvaLookupContract::tableCount))
      if (!std::isfinite(value) || value <= 0.0F) return false;
    return true;
  }
};

struct Vsc32TvaLookupInput {
  std::uint8_t selectorIndex{};
  std::uint8_t noteIndex{};
  std::span<const std::uint8_t> keyFollowTable{};
  std::uint8_t controllerValue{64U};

  [[nodiscard]] bool valid() const noexcept {
    return keyFollowTable.size() >= Vsc32TvaLookupContract::tableCount;
  }
};

struct Vsc32TvaLookupFrame {
  std::uint8_t curveIndex{};
  std::int16_t keyFollowDelta{};
  std::int16_t controllerDelta{};
  std::uint16_t selectorValue{};
  float curveScale{};
  std::uint32_t scaledSamples{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && curveIndex < 256U && keyFollowDelta >= -128 &&
           keyFollowDelta <= 127 && controllerDelta >= -64 &&
           controllerDelta <= 63 && std::isfinite(curveScale) &&
           curveScale > 0.0F;
  }
};

class Vsc32TvaLookup final {
public:
  [[nodiscard]] static Vsc32TvaLookupFrame resolve(
      const Vsc32TvaLookupInput& input,
      const Vsc32TvaLookupTableView& tables) noexcept {
    Vsc32TvaLookupFrame result;
    if (!input.valid() || !tables.valid()) return result;
    result.keyFollowDelta = static_cast<std::int16_t>(
        static_cast<std::int16_t>(input.keyFollowTable[input.noteIndex]) -
        128);
    result.controllerDelta = static_cast<std::int16_t>(input.controllerValue) -
        64;
    const auto scaledIndex =
        (static_cast<float>(result.keyFollowDelta) * 0.015625F) *
            (static_cast<float>(result.controllerDelta) * 0.1F) * 64.0F +
        128.0F;
    if (!std::isfinite(scaledIndex)) return result;
    const auto truncatedIndex = static_cast<int>(std::trunc(scaledIndex));
    result.curveIndex = static_cast<std::uint8_t>(std::clamp(
        truncatedIndex, 0, 255));
    result.curveScale = tables.curveTable[result.curveIndex];
    result.selectorValue = tables.selectorTable[input.selectorIndex];
    const auto scaled = std::trunc(
        static_cast<double>(result.selectorValue) *
        static_cast<double>(result.curveScale));
    if (!std::isfinite(scaled) || scaled < 0.0 ||
        scaled > static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
      return {};
    const auto ownerValue = static_cast<std::uint32_t>(scaled);
    // The recovered code performs IMUL EAX,0x5622 and ADD EAX,0x1e848;
    // unsigned 32-bit wrap is therefore part of the observed boundary.
    const auto numerator = ownerValue * 0x5622U + 0x1e848U;
    result.scaledSamples = numerator / 250000U;
    result.resolved = true;
    return result;
  }
};

// Evidence-backed portamento-duration projection recovered from FUN_001ADB10
// (RVA 0x1ADB10).  The owner supplies the 128-entry time table and its float
// constants; ADEL reproduces the observable short-circuits, sign normalization,
// reverse divide, truncation, and 32-bit 22.05-kHz sample scaling without
// embedding proprietary payloads.
struct Vsc32PortamentoDurationLookupContract {
  static constexpr std::size_t tableCount = 128U;
  static constexpr std::uint32_t sampleScaleNumerator = 0x5622U;
  static constexpr std::uint32_t sampleScaleBias = 0x1e848U;
  static constexpr std::uint32_t sampleScaleDenominator = 250000U;

  bool zeroControlShortCircuit{true};
  bool zeroSentinelShortCircuit{true};
  bool negativeMagnitudeNormalized{true};
  bool byteIndexedTable{true};
  bool reverseDividePreserved{true};
  bool truncationBeforeSampleScaling{true};
  bool fixedSampleScaling{true};
  bool ownerConstantsExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return tableCount == 128U &&
           sampleScaleNumerator == 0x5622U &&
           sampleScaleBias == 0x1e848U &&
           sampleScaleDenominator == 250000U &&
           zeroControlShortCircuit && zeroSentinelShortCircuit &&
           negativeMagnitudeNormalized && byteIndexedTable &&
           reverseDividePreserved && truncationBeforeSampleScaling &&
           fixedSampleScaling && ownerConstantsExternal && allocationFree;
  }
};

struct Vsc32PortamentoDurationLookupLaw {
  // These values correspond to the owner globals referenced by the recovered
  // code. They remain caller-owned so an exact module/table profile can bind
  // them without changing the ADEL ABI.
  float zeroSentinel{};
  float signThreshold{};
  float negativeMagnitudeScale{-1.0F};
  float tableScale{1.0F};

  [[nodiscard]] bool valid() const noexcept {
    return vsc32FiniteFloat(zeroSentinel) &&
           vsc32FiniteFloat(signThreshold) &&
           vsc32FiniteFloat(negativeMagnitudeScale) &&
           vsc32FiniteFloat(tableScale) && tableScale != 0.0F &&
           negativeMagnitudeScale != 0.0F;
  }
};

struct Vsc32PortamentoDurationLookupTableView {
  std::span<const std::uint16_t> durationTable{};
  Vsc32PortamentoDurationLookupLaw law{};

  [[nodiscard]] bool valid() const noexcept {
    return durationTable.size() >=
               Vsc32PortamentoDurationLookupContract::tableCount &&
           law.valid();
  }
};

struct Vsc32PortamentoDurationLookupInput {
  float rawValue{};
  std::uint8_t timeControl{};

  [[nodiscard]] bool valid() const noexcept {
    return vsc32FiniteFloat(rawValue) && timeControl < 128U;
  }
};

struct Vsc32PortamentoDurationLookupFrame {
  std::uint8_t tableIndex{};
  std::uint16_t tableValue{};
  float normalizedValue{};
  std::int32_t truncatedValue{};
  std::uint32_t durationSamples{};
  bool shortCircuited{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    if (!resolved || tableIndex >= 128U) return false;
    if (shortCircuited) return durationSamples == 0U;
    return vsc32FiniteFloat(normalizedValue) && tableValue != 0U;
  }
};

class Vsc32PortamentoDurationLookup final {
public:
  [[nodiscard]] static Vsc32PortamentoDurationLookupFrame resolve(
      const Vsc32PortamentoDurationLookupInput& input,
      const Vsc32PortamentoDurationLookupTableView& tables) noexcept {
    Vsc32PortamentoDurationLookupFrame result;
    if (!input.valid() || !tables.valid()) return result;
    result.tableIndex = input.timeControl;
    result.tableValue = tables.durationTable[result.tableIndex];
    if (input.timeControl == 0U || input.rawValue == tables.law.zeroSentinel) {
      result.shortCircuited = true;
      result.resolved = true;
      return result;
    }
    if (result.tableValue == 0U) return {};
    auto magnitude = input.rawValue;
    if (magnitude < tables.law.signThreshold)
      magnitude *= tables.law.negativeMagnitudeScale;
    if (!vsc32FiniteFloat(magnitude)) return {};
    const auto divisor = static_cast<double>(result.tableValue) *
                         static_cast<double>(tables.law.tableScale);
    if (!std::isfinite(divisor) || divisor == 0.0) return {};
    const auto quotient = static_cast<double>(magnitude) / divisor;
    if (!std::isfinite(quotient)) return {};
    const auto truncated = std::trunc(quotient);
    if (truncated < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
        truncated > static_cast<double>(std::numeric_limits<std::int32_t>::max()))
      return {};
    result.normalizedValue = magnitude;
    result.truncatedValue = static_cast<std::int32_t>(truncated);
    // The owner executes IMUL/ADD in 32-bit EAX and then an unsigned DIV;
    // explicitly model the low-32-bit wrap instead of invoking signed UB.
    const auto wrapped = static_cast<std::uint32_t>(result.truncatedValue) *
                             Vsc32PortamentoDurationLookupContract::sampleScaleNumerator +
                         Vsc32PortamentoDurationLookupContract::sampleScaleBias;
    result.durationSamples = wrapped /
        Vsc32PortamentoDurationLookupContract::sampleScaleDenominator;
    result.resolved = true;
    return result;
  }
};

// Evidence-backed five-level producer recovered from FUN_001ADA26 (RVA
// 0x1ADA26). The owner supplies the 128-entry level table and the two shaping
// constants; this boundary preserves the byte-centering, mirrored-control
// branch, five output values, and caller-owned conversion law.
struct Vsc32PitchLevelProducerContract {
  static constexpr std::size_t tableCount = 128U;
  static constexpr std::size_t stageCount = 5U;
  bool tableIndexedByByte{true};
  bool tableScaleApplied{true};
  bool stageValuesCentredAt64{true};
  bool mirroredControlBranch{true};
  bool fiveStageOutputs{true};
  bool ownerConstantsExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return tableCount == 128U && stageCount == 5U && tableIndexedByByte &&
           tableScaleApplied && stageValuesCentredAt64 &&
           mirroredControlBranch && fiveStageOutputs && ownerConstantsExternal &&
           allocationFree;
  }
};

struct Vsc32PitchLevelProducerLaw {
  float tableScale{0.1F};
  float stageScale{0.015625F};
  float interactionScale{};
  float interactionBias{};

  [[nodiscard]] bool valid() const noexcept {
    return vsc32FiniteFloat(tableScale) && tableScale != 0.0F &&
           vsc32FiniteFloat(stageScale) && stageScale != 0.0F &&
           vsc32FiniteFloat(interactionScale) &&
           vsc32FiniteFloat(interactionBias);
  }
};

struct Vsc32PitchLevelProducerTableView {
  std::span<const std::uint16_t> levelTable{};
  Vsc32PitchLevelProducerLaw law{};

  [[nodiscard]] bool valid() const noexcept {
    return levelTable.size() >= Vsc32PitchLevelProducerContract::tableCount &&
           law.valid();
  }
};

struct Vsc32PitchLevelProducerInput {
  std::uint8_t tableIndex{};
  std::array<std::uint8_t, Vsc32PitchLevelProducerContract::stageCount>
      stageValues{};
  std::uint8_t shapeValue{};
  std::uint8_t controlValue{};

  [[nodiscard]] bool valid() const noexcept {
    if (tableIndex >= 128U || shapeValue >= 128U || controlValue >= 128U)
      return false;
    for (const auto value : stageValues)
      if (value >= 128U) return false;
    return true;
  }
};

struct Vsc32PitchLevelProducerFrame {
  std::array<float, Vsc32PitchLevelProducerContract::stageCount> levels{};
  float tableGain{};
  float interactionGain{};
  bool mirrored{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    if (!resolved || !vsc32FiniteFloat(tableGain) ||
        !vsc32FiniteFloat(interactionGain))
      return false;
    for (const auto value : levels)
      if (!vsc32FiniteFloat(value)) return false;
    return true;
  }
};

class Vsc32PitchLevelProducer final {
public:
  [[nodiscard]] static Vsc32PitchLevelProducerFrame resolve(
      const Vsc32PitchLevelProducerInput& input,
      const Vsc32PitchLevelProducerTableView& tables) noexcept {
    Vsc32PitchLevelProducerFrame result;
    if (!input.valid() || !tables.valid()) return result;
    result.tableGain = static_cast<float>(
        static_cast<double>(tables.levelTable[input.tableIndex]) *
        static_cast<double>(tables.law.tableScale));
    auto shape = static_cast<int>(input.shapeValue);
    auto control = static_cast<int>(input.controlValue);
    if (control < 64) {
      shape = 127 - shape;
      control = 128 - control;
      result.mirrored = true;
    }
    result.interactionGain = static_cast<float>(
        static_cast<double>(shape - 64) *
            static_cast<double>(tables.law.interactionScale) *
            static_cast<double>(control - 64) +
        static_cast<double>(tables.law.interactionBias));
    if (!vsc32FiniteFloat(result.tableGain) ||
        !vsc32FiniteFloat(result.interactionGain)) return {};
    for (std::size_t index = 0U; index < input.stageValues.size(); ++index) {
      const auto centred = static_cast<int>(input.stageValues[index]) - 64;
      result.levels[index] = static_cast<float>(
          static_cast<double>(centred) *
          static_cast<double>(tables.law.stageScale) *
          static_cast<double>(result.tableGain) *
          static_cast<double>(result.interactionGain));
      if (!vsc32FiniteFloat(result.levels[index])) return {};
    }
    result.resolved = true;
    return result;
  }
};

// Evidence-backed envelope-time transform recovered from FUN_001A7329 (RVA
// 0x1A7329). The owner receives a 16-bit time value, an 8-bit parameter, and
// an 8-bit control. ADEL preserves the observed zero short-circuit, midpoint
// branch, x87 truncation boundary, and low-word return without embedding the
// owner's four floating-point constants.
struct Vsc32EnvelopeTimeTransformContract {
  bool zeroInputShortCircuit{true};
  bool parameterByteMasked{true};
  bool controlByteMasked{true};
  bool highBranchReverseDivide{true};
  bool lowBranchMultiply{true};
  bool midpointAt64{true};
  bool ftolTruncation{true};
  bool lowWordResult{true};
  bool ownerConstantsExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return zeroInputShortCircuit && parameterByteMasked &&
           controlByteMasked && highBranchReverseDivide && lowBranchMultiply &&
           midpointAt64 && ftolTruncation && lowWordResult &&
           ownerConstantsExternal && allocationFree;
  }
};

struct Vsc32EnvelopeTimeTransformLaw {
  // The assembly computes:
  //   first = parameterBias - parameter * parameterScale
  //   term = finalBias - first * abs(control - 64) * controlScale
  //   high branch: base / term; low branch: base * term.
  float parameterScale{};
  float parameterBias{};
  float controlScale{};
  float finalBias{};

  [[nodiscard]] bool valid() const noexcept {
    return vsc32FiniteFloat(parameterScale) &&
           vsc32FiniteFloat(parameterBias) && vsc32FiniteFloat(controlScale) &&
           vsc32FiniteFloat(finalBias);
  }
};

struct Vsc32EnvelopeTimeTransformInput {
  std::uint16_t baseValue{};
  std::uint8_t parameterValue{};
  std::uint8_t controlValue{};
};

struct Vsc32EnvelopeTimeTransformFrame {
  std::uint16_t inputValue{};
  std::uint16_t outputValue{};
  std::int32_t truncatedValue{};
  float combinedTerm{};
  bool lowBranch{};
  bool shortCircuited{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    if (!resolved) return false;
    if (shortCircuited) return outputValue == 0U;
    return vsc32FiniteFloat(combinedTerm);
  }
};

class Vsc32EnvelopeTimeTransform final {
public:
  [[nodiscard]] static Vsc32EnvelopeTimeTransformFrame resolve(
      const Vsc32EnvelopeTimeTransformInput& input,
      const Vsc32EnvelopeTimeTransformLaw& law) noexcept {
    Vsc32EnvelopeTimeTransformFrame result;
    result.inputValue = input.baseValue;
    if (!law.valid()) return result;
    if (input.baseValue == 0U) {
      result.shortCircuited = true;
      result.resolved = true;
      return result;
    }
    const auto parameter = static_cast<double>(input.parameterValue);
    const auto control = static_cast<int>(input.controlValue);
    const auto distance = static_cast<double>(
        control >= 64 ? control - 64 : 64 - control);
    const auto first = static_cast<double>(law.parameterBias) -
                       parameter * static_cast<double>(law.parameterScale);
    const auto combined = static_cast<double>(law.finalBias) -
                          first * distance *
                              static_cast<double>(law.controlScale);
    if (!std::isfinite(combined)) return {};
    result.combinedTerm = static_cast<float>(combined);
    result.lowBranch = control < 64;
    const auto transformed = result.lowBranch
                                 ? static_cast<double>(input.baseValue) * combined
                                 : static_cast<double>(input.baseValue) / combined;
    if (!std::isfinite(transformed)) return {};
    const auto truncated = std::trunc(transformed);
    if (truncated < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
        truncated > static_cast<double>(std::numeric_limits<std::int32_t>::max()))
      return {};
    result.truncatedValue = static_cast<std::int32_t>(truncated);
    result.outputValue = static_cast<std::uint16_t>(
        static_cast<std::uint32_t>(result.truncatedValue));
    result.resolved = true;
    return result;
  }
};

// Per-voice output-amplitude ramp recovered at runtime +0x80..+0x90. The
// caller supplies float and fixed start/target mirrors; this join computes the
// deterministic per-block steps while leaving packed SIMD representation and
// owner gain-table conversion outside ADEL.
struct Vsc32GainRampContract {
  bool floatStartTargetForwarded{true};
  bool fixedStartTargetForwarded{true};
  bool floatStepRecurrence{true};
  bool fixedStepRecurrence{true};
  bool nonNegativeFloatGain{true};
  bool packedArithmeticExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return floatStartTargetForwarded && fixedStartTargetForwarded &&
           floatStepRecurrence && fixedStepRecurrence &&
           nonNegativeFloatGain && packedArithmeticExternal && allocationFree;
  }
};

struct Vsc32GainRampInput {
  float start{};
  float target{};
  std::uint32_t fixedStart{};
  std::uint32_t fixedTarget{};
  std::uint32_t blockFrames{};

  [[nodiscard]] bool valid() const noexcept {
    return std::isfinite(start) && std::isfinite(target) && start >= 0.0F &&
           target >= 0.0F && blockFrames != 0U && fixedStart <= 0x7fffffffU &&
           fixedTarget <= 0x7fffffffU;
  }
};

struct Vsc32GainRampFrame {
  float start{};
  float target{};
  float floatStep{};
  std::uint32_t fixedStart{};
  std::uint32_t fixedTarget{};
  std::int32_t fixedStep{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && std::isfinite(start) && std::isfinite(target) &&
           std::isfinite(floatStep) && start >= 0.0F && target >= 0.0F &&
           fixedStart <= 0x7fffffffU && fixedTarget <= 0x7fffffffU;
  }
};

class Vsc32GainRamp final {
public:
  [[nodiscard]] static Vsc32GainRampFrame resolve(
      const Vsc32GainRampInput& input) noexcept {
    Vsc32GainRampFrame result;
    if (!input.valid()) return result;
    result.start = input.start;
    result.target = input.target;
    result.fixedStart = input.fixedStart;
    result.fixedTarget = input.fixedTarget;
    const auto frames = static_cast<float>(input.blockFrames);
    result.floatStep = (input.target - input.start) / frames;
    const auto fixedDelta = static_cast<std::int64_t>(input.fixedTarget) -
        static_cast<std::int64_t>(input.fixedStart);
    result.fixedStep = static_cast<std::int32_t>(
        fixedDelta / static_cast<std::int64_t>(input.blockFrames));
    result.resolved = std::isfinite(result.floatStep);
    return result;
  }
};

// Pointer-free sample traversal state paired with Vsc32SampleDescriptor.  A
// native renderer can consume this after preparation; the interpolation
// kernel and exact owner pitch words remain separate evidence-bound inputs.
enum class Vsc32SampleCursorMode : std::uint8_t {
  oneShot,
  forwardLoop,
  pingPongLoop,
};

struct Vsc32SampleCursorContract {
  std::uint32_t sampleLength{1U};
  std::uint32_t loopStart{};
  std::uint32_t loopEnd{1U};
  Vsc32SampleCursorMode mode{Vsc32SampleCursorMode::forwardLoop};
  double initialPhaseIncrement{1.0};
  double sustainPhaseIncrement{1.0};
  double dynamicPitchRatio{1.0};
  bool absolutePcm{true};
  bool loopEndExclusive{true};
  bool sustainPitchAfterFirstTraversal{true};
  bool dynamicPitchRatioApplied{true};
  bool nativeCursorStateImplemented{true};
  bool exactOwnerInterpolationProven{false};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto modeValid = static_cast<std::uint8_t>(mode) <=
        static_cast<std::uint8_t>(Vsc32SampleCursorMode::pingPongLoop);
    const auto incrementValid = [](const double value) noexcept {
      return value > 0.0 && value <= 1024.0;
    };
    if (!modeValid || sampleLength == 0U || !incrementValid(initialPhaseIncrement) ||
        !incrementValid(sustainPhaseIncrement) ||
        !incrementValid(dynamicPitchRatio) || !absolutePcm ||
        !loopEndExclusive || !sustainPitchAfterFirstTraversal ||
        !dynamicPitchRatioApplied || !nativeCursorStateImplemented)
      return false;
    if (mode == Vsc32SampleCursorMode::oneShot)
      return loopStart == 0U && loopEnd == 0U;
    return loopStart < loopEnd && loopEnd <= sampleLength;
  }
};

struct Vsc32InterpolationJoinContract {
  bool signedEightBitInput{true};
  bool twoPointLinearScalar{true};
  bool fractionalPhaseAccepted{true};
  bool allocationFree{true};
  bool packedBackendExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return signedEightBitInput && twoPointLinearScalar &&
           fractionalPhaseAccepted && allocationFree && packedBackendExternal;
  }
};

// Prepared owner envelope curves are an optional value input.  The ADEL
// boundary validates and samples them without owning a table, pointer, or
// allocation; the default VSC32 state machine continues to use its documented
// fallback curve until an owner table is independently bound.
struct Vsc32EnvelopeCurveJoinContract {
  static constexpr std::uint16_t maxCurvePoints = 256U;

  bool normalizedCurveInput{true};
  bool fractionalPhaseAccepted{true};
  bool endpointAnchored{true};
  bool allocationFree{true};
  bool ownerCurveTablesExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return maxCurvePoints == 256U && normalizedCurveInput &&
           fractionalPhaseAccepted && endpointAnchored && allocationFree &&
           ownerCurveTablesExternal;
  }
};

class Vsc32EnvelopeCurveJoin final {
public:
  [[nodiscard]] static bool sample(
      const std::span<const float> curve, const float fraction,
      float& output) noexcept {
    if (curve.empty() || curve.size() >
            Vsc32EnvelopeCurveJoinContract::maxCurvePoints ||
        !std::isfinite(fraction) || fraction < 0.0F || fraction > 1.0F)
      return false;
    for (const auto value : curve)
      if (!std::isfinite(value) || value < 0.0F || value > 1.0F)
        return false;
    if (curve.size() == 1U) {
      output = curve.front();
      return true;
    }
    const auto position = fraction *
        static_cast<float>(curve.size() - 1U);
    const auto lower = static_cast<std::size_t>(position);
    const auto upper = std::min(lower + 1U, curve.size() - 1U);
    const auto local = position - static_cast<float>(lower);
    output = curve[lower] + (curve[upper] - curve[lower]) * local;
    return std::isfinite(output);
  }
};

// Deterministic scalar sample interpolation at the ADEL boundary. The phase
// fraction is supplied by the value cursor; packed MMX/SSE kernels remain a
// separate evidence domain until their lane rounding and saturation are bound.
class Vsc32LinearInterpolator final {
public:
  [[nodiscard]] static bool interpolate(
      const float first, const float second, const float fraction,
      float& output) noexcept {
    if (!std::isfinite(first) || !std::isfinite(second) ||
        !std::isfinite(fraction) || fraction < 0.0F || fraction > 1.0F)
      return false;
    output = first + (second - first) * fraction;
    return std::isfinite(output);
  }

  [[nodiscard]] static bool interpolateSigned8(
      const std::int8_t first, const std::int8_t second,
      const float fraction, float& output) noexcept {
    return interpolate(static_cast<float>(first) / 128.0F,
                       static_cast<float>(second) / 128.0F, fraction, output);
  }
};

// Allocation-free VSC32 sample-clock state.  This is intentionally a value
// cursor: prepared waveform storage and interpolation remain separate inputs,
// while loop direction and first-traversal pitch transitions are deterministic.
class Vsc32SampleCursor final {
public:
  [[nodiscard]] bool start(const Vsc32SampleCursorContract& contract) noexcept {
    if (!contract.valid()) return false;
    contract_ = contract;
    phase_ = 0.0;
    direction_ = 1;
    traversedLoop_ = false;
    active_ = true;
    increment_ = contract_.initialPhaseIncrement * contract_.dynamicPitchRatio;
    return true;
  }

  void stop() noexcept { active_ = false; }

  [[nodiscard]] bool active() const noexcept { return active_; }
  [[nodiscard]] double phase() const noexcept { return phase_; }
  [[nodiscard]] int direction() const noexcept { return direction_; }
  [[nodiscard]] bool traversedLoop() const noexcept { return traversedLoop_; }
  [[nodiscard]] double increment() const noexcept { return increment_; }
  [[nodiscard]] Vsc32SampleCursorMode mode() const noexcept {
    return contract_.mode;
  }

  [[nodiscard]] bool setDynamicPitchRatio(const double ratio) noexcept {
    if (!std::isfinite(ratio) || ratio <= 0.0 || ratio > 1024.0) return false;
    contract_.dynamicPitchRatio = ratio;
    const auto base = traversedLoop_ && contract_.sustainPitchAfterFirstTraversal
        ? contract_.sustainPhaseIncrement
        : contract_.initialPhaseIncrement;
    increment_ = base * ratio;
    return true;
  }

  void advance() noexcept {
    if (!active_) return;
    phase_ += static_cast<double>(direction_) * increment_;
    if (contract_.mode == Vsc32SampleCursorMode::oneShot) {
      if (phase_ >= static_cast<double>(contract_.sampleLength)) {
        phase_ = static_cast<double>(contract_.sampleLength);
        active_ = false;
      }
      return;
    }

    const auto loopStart = static_cast<double>(contract_.loopStart);
    const auto loopEnd = static_cast<double>(contract_.loopEnd);
    const auto switchToSustain = [this]() noexcept {
      traversedLoop_ = true;
      if (contract_.sustainPitchAfterFirstTraversal)
        increment_ = contract_.sustainPhaseIncrement *
            contract_.dynamicPitchRatio;
    };
    if (contract_.mode == Vsc32SampleCursorMode::forwardLoop) {
      while (phase_ >= loopEnd) {
        phase_ = loopStart + (phase_ - loopEnd);
        switchToSustain();
      }
      return;
    }

    while (direction_ > 0 && phase_ >= loopEnd) {
      phase_ = loopEnd - (phase_ - loopEnd);
      if (phase_ >= loopEnd)
        phase_ = std::nextafter(loopEnd, loopStart);
      direction_ = -1;
      switchToSustain();
    }
    while (direction_ < 0 && phase_ < loopStart) {
      phase_ = loopStart + (loopStart - phase_);
      direction_ = 1;
      switchToSustain();
    }
  }

private:
  Vsc32SampleCursorContract contract_{};
  double phase_{};
  double increment_{};
  int direction_{1};
  bool traversedLoop_{};
  bool active_{};
};

// Prepared-sample read join.  This is the executable bridge between the
// pointer-free descriptor/cursor contracts and the proven scalar signed-8
// interpolation law.  The PCM span is caller-owned and transient; no sample
// pointer or owner container crosses the ADEL value boundary.
struct Vsc32SampleReadContract {
  bool descriptorBoundsChecked{true};
  bool cursorBoundsChecked{true};
  bool signedEightBitNormalized{true};
  bool scalarInterpolationApplied{true};
  bool loopEndExclusive{true};
  bool packedKernelExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return descriptorBoundsChecked && cursorBoundsChecked &&
           signedEightBitNormalized && scalarInterpolationApplied &&
           loopEndExclusive && packedKernelExternal && allocationFree;
  }
};

struct Vsc32SampleReadFrame {
  std::uint32_t sampleIndex{};
  std::uint32_t sampleLength{};
  float fraction{};
  float value{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && sampleLength != 0U && sampleIndex < sampleLength &&
           std::isfinite(fraction) && fraction >= 0.0F && fraction <= 1.0F &&
           std::isfinite(value) && value >= -1.0F && value <= 1.0F;
  }
};

class Vsc32SampleReadJoin final {
public:
  [[nodiscard]] static Vsc32SampleReadFrame resolve(
      const Vsc32SampleDescriptor& descriptor,
      const Vsc32SampleCursor& cursor,
      const std::span<const std::int8_t> pcm) noexcept {
    Vsc32SampleReadFrame result;
    if (!descriptor.valid(pcm.size()) || !cursor.active()) return result;
    const auto phase = cursor.phase();
    if (!std::isfinite(phase) || phase < 0.0 ||
        phase >= static_cast<double>(descriptor.sampleLength))
      return result;
    const auto index = static_cast<std::size_t>(phase);
    if (index >= descriptor.sampleLength) return result;
    // Loop end is exclusive: the interpolation neighbour at the final loop
    // sample wraps to loopStart instead of leaking into the post-loop tail.
    const auto next = descriptor.looped && index + 1U >= descriptor.loopEnd
        ? static_cast<std::size_t>(descriptor.loopStart)
        : std::min(index + 1U,
                   static_cast<std::size_t>(descriptor.sampleLength - 1U));
    float value = 0.0F;
    if (!Vsc32LinearInterpolator::interpolateSigned8(
            pcm[descriptor.pcmOffset + index],
            pcm[descriptor.pcmOffset + next],
            static_cast<float>(phase - static_cast<double>(index)), value))
      return result;
    result.sampleIndex = static_cast<std::uint32_t>(index);
    result.sampleLength = descriptor.sampleLength;
    result.fraction = static_cast<float>(phase - static_cast<double>(index));
    result.value = value;
    result.resolved = true;
    return result;
  }
};

struct Vsc32ZoneContract {
  std::uint8_t keyLow{};
  std::uint8_t keyHigh{127};
  std::uint8_t velocityLow{1};
  std::uint8_t velocityHigh{127};
  std::uint16_t sampleIndex{};
  std::int16_t coarseTuning{};
  std::int16_t fineTuning{};
  std::uint8_t level{127};

  [[nodiscard]] constexpr bool valid(std::size_t sampleCount) const noexcept {
    return keyLow <= keyHigh && keyHigh < 128 && velocityLow >= 1 &&
           velocityLow <= velocityHigh && velocityHigh < 128 &&
           sampleIndex < sampleCount && level <= 127;
  }
};

// Prepared-model key/velocity zone resolution.  A zone is selected by the
// first valid range match; the resolver owns only the value-level decision and
// never dereferences an owner waveform or catalog pointer on the realtime path.
enum class Vsc32ZoneResolutionStatus : std::uint8_t {
  invalid,
  unresolved,
  resolved,
};

struct Vsc32ZoneResolutionContract {
  bool keyVelocityGating{true};
  bool firstMatchWins{true};
  bool invalidZoneRejected{true};
  bool unresolvedReported{true};
  bool sampleIndexBounded{true};
  bool allocatorZoneIndexBinding{true};
  bool allocationFree{true};
  bool ownerWaveformExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return keyVelocityGating && firstMatchWins && invalidZoneRejected &&
           unresolvedReported && sampleIndexBounded &&
           allocatorZoneIndexBinding && allocationFree && ownerWaveformExternal;
  }
};

struct Vsc32ZoneResolutionResult {
  static constexpr std::uint16_t noZone = 0xffffU;

  Vsc32ZoneResolutionStatus status{Vsc32ZoneResolutionStatus::invalid};
  std::uint16_t zoneIndex{noZone};
  std::uint8_t key{};
  std::uint8_t velocity{};
  Vsc32ZoneContract zone{};

  [[nodiscard]] constexpr bool valid(const std::size_t sampleCount) const noexcept {
    const auto statusValid =
        static_cast<std::uint8_t>(status) <=
        static_cast<std::uint8_t>(Vsc32ZoneResolutionStatus::resolved);
    if (!statusValid || key >= 128U || velocity == 0U || velocity >= 128U)
      return false;
    if (status == Vsc32ZoneResolutionStatus::unresolved)
      return zoneIndex == noZone;
    return status == Vsc32ZoneResolutionStatus::resolved &&
           zoneIndex != noZone && zone.valid(sampleCount) &&
           key >= zone.keyLow && key <= zone.keyHigh &&
           velocity >= zone.velocityLow && velocity <= zone.velocityHigh;
  }
};

// Allocation-free lookup over caller-owned prepared zones.  Invalid zone
// records reject the batch rather than being silently skipped; a valid input
// with no matching range is an explicit unresolved result.
class Vsc32ZoneResolver final {
public:
  [[nodiscard]] static Vsc32ZoneResolutionResult resolve(
      const std::uint8_t key, const std::uint8_t velocity,
      const std::span<const Vsc32ZoneContract> zones,
      const std::size_t sampleCount) noexcept {
    Vsc32ZoneResolutionResult result;
    result.key = key;
    result.velocity = velocity;
    if (key >= 128U || velocity == 0U || velocity >= 128U ||
        sampleCount == 0U || zones.size() > Vsc32ZoneResolutionResult::noZone)
      return result;
    for (std::size_t index = 0U; index < zones.size(); ++index) {
      const auto& zone = zones[index];
      if (!zone.valid(sampleCount)) return result;
      if (key < zone.keyLow || key > zone.keyHigh ||
          velocity < zone.velocityLow || velocity > zone.velocityHigh)
        continue;
      result.status = Vsc32ZoneResolutionStatus::resolved;
      result.zoneIndex = static_cast<std::uint16_t>(index);
      result.zone = zone;
      return result;
    }
    result.status = Vsc32ZoneResolutionStatus::unresolved;
    return result;
  }
};

enum class Vsc32EffectBus : std::uint8_t {
  dryLeft,
  dryRight,
  delay,
  reverb,
  chorus,
};

struct Vsc32EffectRoutingContract {
  std::uint8_t sendMask{}; // bit 0=reverb, bit 1=chorus, bit 2=delay.
  float reverbSend{};
  float chorusSend{};
  float delaySend{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return sendMask < 8 && reverbSend >= 0.0F && reverbSend <= 1.0F &&
           chorusSend >= 0.0F && chorusSend <= 1.0F && delaySend >= 0.0F &&
           delaySend <= 1.0F;
  }
};

// Pointer-free per-voice send projection.  The three low mask bits select
// reverb, chorus, and delay writes respectively; global effect switches gate
// those writes without changing the normalized source sends.  Effect DSP and
// cross-send recurrence remain separate prepared/runtime concerns.
struct Vsc32EffectBusJoinContract {
  bool dryStereoSeparated{true};
  bool sendMaskUsesThreeLowBits{true};
  bool sendsNormalizedBy127{true};
  bool globalEnableGatesApplied{true};
  bool tvfGateForwarded{true};
  bool allocationFree{true};
  bool crossSendOrderExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return dryStereoSeparated && sendMaskUsesThreeLowBits &&
           sendsNormalizedBy127 && globalEnableGatesApplied &&
           tvfGateForwarded && allocationFree &&
           crossSendOrderExternal;
  }
};

enum class Vsc32VoiceLifecycle : std::uint8_t {
  free,
  keyDown,
  sustained,
  release,
};

struct Vsc32VoiceStateContract {
  Vsc32VoiceLifecycle lifecycle{Vsc32VoiceLifecycle::free};
  std::uint64_t noteId{};
  std::uint8_t channel{};
  std::uint8_t note{};
  std::uint16_t zoneIndex{};
  std::uint64_t startOrder{};
  Vsc32EnvelopePhase envelopePhase{Vsc32EnvelopePhase::idle};
  float envelopeLevel{};
  double samplePhase{};
  std::int8_t sampleDirection{1};
  bool sampleTraversedLoop{};
  Vsc32SampleCursorMode sampleCursorMode{Vsc32SampleCursorMode::forwardLoop};
  bool sostenutoCaptured{};
  bool holdCaptured{};
  // Source port and attack velocity are part of voice identity.  Keeping
  // them in the ADEL record prevents a multi-port renderer from accidentally
  // joining a voice to channel state from port zero or losing velocity
  // semantics before the native DSP boundary.
  std::uint8_t port{};
  std::uint8_t velocity{};
  // Prepared descriptor ordinal selected by the key/velocity resolver.  This
  // is metadata only; the PCM container remains an external prepared input.
  std::uint16_t sampleIndex{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (channel >= 16 || note >= 128 || port >= midiPortCount) return false;
    const auto phaseValid = static_cast<std::uint8_t>(envelopePhase) <=
        static_cast<std::uint8_t>(Vsc32EnvelopePhase::release);
    const auto cursorModeValid = static_cast<std::uint8_t>(sampleCursorMode) <=
        static_cast<std::uint8_t>(Vsc32SampleCursorMode::pingPongLoop);
    if (!phaseValid || !cursorModeValid || envelopeLevel < 0.0F ||
        envelopeLevel > 1.0F || samplePhase < 0.0 ||
        (sampleDirection != 1 && sampleDirection != -1))
      return false;
    if (lifecycle == Vsc32VoiceLifecycle::free)
      return noteId == 0 && startOrder == 0 &&
             envelopePhase == Vsc32EnvelopePhase::idle &&
             envelopeLevel == 0.0F && samplePhase == 0.0 &&
             sampleDirection == 1 && !sampleTraversedLoop &&
             !sostenutoCaptured && !holdCaptured && port == 0U &&
             velocity == 0U && sampleIndex == 0U;
    return noteId != 0 && startOrder != 0 &&
           envelopePhase != Vsc32EnvelopePhase::idle && velocity >= 1U;
  }
};

// Allocation-free native voice membership with the owner-observed victim
// ordering: release tails first, then sustained voices, then key-down voices.
// This pool owns lifecycle metadata only; waveform/DSP state stays in the
// prepared-model renderer and is never allocated from the audio thread.
class Vsc32VoiceAllocator final {
public:
  static constexpr std::size_t capacity = 64U;
  static constexpr std::size_t noVoice = capacity;

  // The owner exposes up to 128 records, while this native handoff has 64
  // preallocated slots.  A caller may select a lower effective limit without
  // reallocating or changing the fixed record layout.
  [[nodiscard]] bool setPolyphonyLimit(const std::uint16_t limit) noexcept {
    if (limit < 2U || limit > capacity) return false;
    polyphonyLimit_ = static_cast<std::uint8_t>(limit);
    return true;
  }

  [[nodiscard]] std::size_t polyphonyLimit() const noexcept {
    return polyphonyLimit_;
  }

  [[nodiscard]] std::size_t allocate(const std::uint64_t noteId,
                                     const std::uint8_t channel,
                                     const std::uint8_t note,
                                     const std::uint16_t zoneIndex) noexcept {
    return allocate(noteId, 0U, channel, note, zoneIndex, 127U);
  }

  [[nodiscard]] std::size_t allocate(const std::uint64_t noteId,
                                     const std::uint8_t port,
                                     const std::uint8_t channel,
                                     const std::uint8_t note,
                                     const std::uint16_t zoneIndex,
                                     const std::uint8_t velocity) noexcept {
    if (noteId == 0U || port >= midiPortCount || channel >= 16U ||
        note >= 128U || velocity == 0U)
      return noVoice;
    std::size_t selected = noVoice;
    for (std::size_t index = 0U; index < polyphonyLimit_; ++index) {
      if (voices_[index].lifecycle == Vsc32VoiceLifecycle::free) {
        selected = index;
        break;
      }
    }
    if (selected == noVoice) {
      const auto rank = [](const Vsc32VoiceLifecycle lifecycle) noexcept {
        switch (lifecycle) {
          case Vsc32VoiceLifecycle::release: return 0U;
          case Vsc32VoiceLifecycle::sustained: return 1U;
          case Vsc32VoiceLifecycle::keyDown: return 2U;
          case Vsc32VoiceLifecycle::free: return 3U;
        }
        return 3U;
      };
      for (std::size_t index = 0U; index < polyphonyLimit_; ++index) {
        if (selected == noVoice ||
            rank(voices_[index].lifecycle) <
                rank(voices_[selected].lifecycle) ||
            (rank(voices_[index].lifecycle) ==
                 rank(voices_[selected].lifecycle) &&
             voices_[index].startOrder < voices_[selected].startOrder))
          selected = index;
      }
      ++stealCount_;
    }
    auto& voice = voices_[selected];
    envelopes_[selected].stop();
    envelopeConfigured_[selected] = false;
    cursors_[selected].stop();
    cursorConfigured_[selected] = false;
    voice = {};
    voice.lifecycle = Vsc32VoiceLifecycle::keyDown;
    voice.noteId = noteId;
    voice.channel = channel;
    voice.note = note;
    voice.zoneIndex = zoneIndex;
    voice.startOrder = nextStartOrder_++;
    voice.port = port;
    voice.velocity = velocity;
    voice.sampleIndex = 0U;
    voice.envelopePhase = Vsc32EnvelopePhase::attack1;
    voice.envelopeLevel = 0.0F;
    voice.samplePhase = 0.0;
    voice.sampleDirection = 1;
    voice.sampleTraversedLoop = false;
    voice.sampleCursorMode = Vsc32SampleCursorMode::forwardLoop;
    return selected;
  }

  // GS SINGLE assign mode replaces an already sounding voice when the same
  // note is retriggered on the same source port/channel.  LIMITED-MULTI and
  // FULL-MULTI retain the normal bounded-pool allocation here; their exact
  // repeated-note limits are owner-specific and remain a downstream policy.
  [[nodiscard]] std::size_t allocate(
      const std::uint64_t noteId, const std::uint8_t port,
      const std::uint8_t channel, const std::uint8_t note,
      const std::uint16_t zoneIndex, const std::uint8_t velocity,
      const GsAssignMode assignMode) noexcept {
    if (static_cast<std::uint8_t>(assignMode) >
        static_cast<std::uint8_t>(GsAssignMode::fullMulti))
      return noVoice;
    if (assignMode == GsAssignMode::single) {
      for (std::size_t index = 0U; index < polyphonyLimit_; ++index) {
        const auto& voice = voices_[index];
        if (voice.lifecycle == Vsc32VoiceLifecycle::free ||
            voice.port != port || voice.channel != channel ||
            voice.note != note)
          continue;
        voices_[index] = {};
        envelopes_[index].stop();
        envelopeConfigured_[index] = false;
        cursors_[index].stop();
        cursorConfigured_[index] = false;
        break;
      }
    }
    return allocate(noteId, port, channel, note, zoneIndex, velocity);
  }

  // MIDI Mono Mode On carries a bounded voice count. Keep that count on the
  // native lifecycle boundary: before a new note is allocated, evict the
  // oldest active voice for the same source-port/channel until the requested
  // count is available. Zero is the MIDI-defined "receiver voices" value and
  // therefore maps to the 16-channel upper bound. This is deliberately a
  // fixed-storage operation; no owner allocator or DSP state is consulted.
  [[nodiscard]] bool enforceMonoVoiceCount(
      const std::uint8_t port, const std::uint8_t channel,
      const std::uint8_t requestedCount) noexcept {
    if (port >= midiPortCount || channel >= midiChannelCount ||
        requestedCount > midiChannelCount)
      return false;
    const auto limit = requestedCount == 0U
        ? midiChannelCount
        : static_cast<std::size_t>(requestedCount);
    while (true) {
      std::size_t active{};
      std::size_t oldest = noVoice;
      for (std::size_t index = 0U; index < capacity; ++index) {
        const auto& voice = voices_[index];
        if (voice.lifecycle == Vsc32VoiceLifecycle::free ||
            voice.port != port || voice.channel != channel)
          continue;
        ++active;
        if (oldest == noVoice ||
            voice.startOrder < voices_[oldest].startOrder)
          oldest = index;
      }
      if (active < limit || oldest == noVoice) return true;
      voices_[oldest] = {};
      envelopes_[oldest].stop();
      envelopeConfigured_[oldest] = false;
      cursors_[oldest].stop();
      cursorConfigured_[oldest] = false;
    }
  }

  // Bind a previously validated prepared-model zone to the voice identity.
  // The resolver result carries only the ordinal and value record; waveform
  // storage remains an owner/prepared-model concern.
  [[nodiscard]] std::size_t allocate(
      const std::uint64_t noteId, const std::uint8_t port,
      const std::uint8_t channel, const std::uint8_t note,
      const std::uint8_t velocity, const Vsc32ZoneResolutionResult& zone,
      const std::size_t sampleCount) noexcept {
    if (zone.status != Vsc32ZoneResolutionStatus::resolved ||
        !zone.valid(sampleCount))
      return noVoice;
    const auto index = allocate(noteId, port, channel, note, zone.zoneIndex,
                                velocity);
    if (index != noVoice) voices_[index].sampleIndex = zone.zone.sampleIndex;
    return index;
  }

  // Bind a prepared envelope to one allocated voice. The contract is copied
  // into fixed storage; no owner pointers or allocations cross the realtime
  // boundary. Until exact TVA/TVF parameters are bound, allocate() retains
  // the explicit attack1/zero-level metadata.
  [[nodiscard]] bool configureEnvelope(
      const std::size_t index,
      const Vsc32EnvelopeContract& contract) noexcept {
    if (index >= capacity || voices_[index].lifecycle == Vsc32VoiceLifecycle::free)
      return false;
    if (!envelopes_[index].start(contract)) return false;
    envelopeConfigured_[index] = true;
    syncEnvelope(index);
    return true;
  }

  [[nodiscard]] bool advanceEnvelope(
      const std::size_t index, const double seconds) noexcept {
    return advanceEnvelope(index, seconds, Vsc32EnvelopeCurveInput{});
  }

  // Curve-aware variant for a live voice. The view is consumed transiently by
  // the bound state machine; no caller-owned curve storage is retained.
  [[nodiscard]] bool advanceEnvelope(
      const std::size_t index, const double seconds,
      const Vsc32EnvelopeCurveInput& curves) noexcept {
    if (index >= capacity || !envelopeConfigured_[index] ||
        voices_[index].lifecycle == Vsc32VoiceLifecycle::free ||
        !curves.valid())
      return false;
    if (!envelopes_[index].advance(seconds, curves)) return false;
    syncEnvelope(index);
    if (!envelopes_[index].active() &&
        voices_[index].lifecycle == Vsc32VoiceLifecycle::release) {
      voices_[index] = {};
      envelopeConfigured_[index] = false;
    }
    return true;
  }

  // Advance all configured envelopes in one bounded pass at a renderer block
  // boundary. This operation is allocation-free and lock-free.
  void advanceEnvelopes(const double seconds) noexcept {
    advanceEnvelopes(seconds, Vsc32EnvelopeCurveInput{});
  }

  // Bounded batch variant used by a renderer block. Each configured voice
  // selects the curve corresponding to its own active stage.
  void advanceEnvelopes(
      const double seconds, const Vsc32EnvelopeCurveInput& curves) noexcept {
    if (!std::isfinite(seconds) || seconds < 0.0) return;
    if (!curves.valid()) return;
    for (std::size_t index = 0U; index < capacity; ++index)
      if (envelopeConfigured_[index] &&
          voices_[index].lifecycle != Vsc32VoiceLifecycle::free)
        (void)advanceEnvelope(index, seconds, curves);
  }

  // Bind and advance the pointer-free sample cursor associated with a voice.
  // Waveform storage and interpolation remain prepared-model inputs; only
  // deterministic traversal state is published in the voice record.
  [[nodiscard]] bool configureSampleCursor(
      const std::size_t index,
      const Vsc32SampleCursorContract& contract) noexcept {
    if (index >= capacity || voices_[index].lifecycle == Vsc32VoiceLifecycle::free)
      return false;
    if (!cursors_[index].start(contract)) return false;
    cursorConfigured_[index] = true;
    syncCursor(index);
    return true;
  }

  [[nodiscard]] bool advanceSampleCursor(const std::size_t index) noexcept {
    if (index >= capacity || !cursorConfigured_[index] ||
        voices_[index].lifecycle == Vsc32VoiceLifecycle::free)
      return false;
    cursors_[index].advance();
    syncCursor(index);
    return true;
  }

  void advanceSampleCursors() noexcept {
    for (std::size_t index = 0U; index < capacity; ++index)
      if (cursorConfigured_[index] &&
          voices_[index].lifecycle != Vsc32VoiceLifecycle::free)
        (void)advanceSampleCursor(index);
  }

  [[nodiscard]] bool setSampleCursorPitchRatio(
      const std::size_t index, const double ratio) noexcept {
    if (index >= capacity || !cursorConfigured_[index] ||
        voices_[index].lifecycle == Vsc32VoiceLifecycle::free)
      return false;
    if (!cursors_[index].setDynamicPitchRatio(ratio)) return false;
    syncCursor(index);
    return true;
  }

  void markSustained(const std::uint64_t noteId) noexcept {
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.noteId != noteId ||
          voice.lifecycle != Vsc32VoiceLifecycle::keyDown)
        continue;
      voice.lifecycle = Vsc32VoiceLifecycle::sustained;
      if (!envelopeConfigured_[index])
        voice.envelopePhase = Vsc32EnvelopePhase::decay2;
    }
  }

  void markChannelSustained(const std::uint8_t channel) noexcept {
    markChannelSustained(0U, channel);
  }

  void markChannelSustained(const std::uint8_t port,
                            const std::uint8_t channel) noexcept {
    if (port >= midiPortCount) return;
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.port != port || voice.channel != channel ||
          voice.lifecycle != Vsc32VoiceLifecycle::keyDown)
        continue;
      voice.lifecycle = Vsc32VoiceLifecycle::sustained;
      if (!envelopeConfigured_[index])
        voice.envelopePhase = Vsc32EnvelopePhase::decay2;
    }
  }

  // Capture only notes that were already down when Sostenuto engaged. Notes
  // started afterward must not inherit the pedal's sustain state.
  void captureSostenuto(const std::uint8_t channel) noexcept {
    captureSostenuto(0U, channel);
  }

  void captureSostenuto(const std::uint8_t port,
                        const std::uint8_t channel) noexcept {
    if (port >= midiPortCount) return;
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.port != port || voice.channel != channel ||
          voice.lifecycle != Vsc32VoiceLifecycle::keyDown)
        continue;
      voice.lifecycle = Vsc32VoiceLifecycle::sustained;
      voice.sostenutoCaptured = true;
      if (!envelopeConfigured_[index])
        voice.envelopePhase = Vsc32EnvelopePhase::decay2;
    }
  }

  // Hold-1 captures a voice when its key is released while the pedal is
  // down. Keeping that distinction avoids releasing still-keyed voices when
  // the pedal is pressed or lifted.
  void captureHold(const std::uint8_t channel,
                   const std::uint8_t note) noexcept {
    captureHold(0U, channel, note);
  }

  void captureHold(const std::uint8_t port, const std::uint8_t channel,
                   const std::uint8_t note) noexcept {
    if (port >= midiPortCount) return;
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.port != port || voice.channel != channel ||
          voice.note != note ||
          (voice.lifecycle != Vsc32VoiceLifecycle::keyDown &&
           !(voice.lifecycle == Vsc32VoiceLifecycle::sustained &&
             voice.sostenutoCaptured)) ||
          voice.holdCaptured)
        continue;
      voice.lifecycle = Vsc32VoiceLifecycle::sustained;
      voice.holdCaptured = true;
      if (!envelopeConfigured_[index])
        voice.envelopePhase = Vsc32EnvelopePhase::decay2;
    }
  }

  [[nodiscard]] bool sostenutoCaptured(const std::uint8_t channel,
                                        const std::uint8_t note) const noexcept {
    return sostenutoCaptured(0U, channel, note);
  }

  [[nodiscard]] bool sostenutoCaptured(const std::uint8_t port,
                                       const std::uint8_t channel,
                                       const std::uint8_t note) const noexcept {
    if (port >= midiPortCount) return false;
    for (const auto& voice : voices_)
      if (voice.port == port && voice.channel == channel &&
          voice.note == note &&
          voice.lifecycle != Vsc32VoiceLifecycle::free &&
          voice.sostenutoCaptured)
        return true;
    return false;
  }

  void releaseSostenuto(const std::uint8_t channel) noexcept {
    releaseSostenuto(0U, channel);
  }

  void releaseSostenuto(const std::uint8_t port,
                        const std::uint8_t channel) noexcept {
    if (port >= midiPortCount) return;
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.port != port || voice.channel != channel ||
          !voice.sostenutoCaptured ||
          voice.lifecycle == Vsc32VoiceLifecycle::free)
        continue;
      voice.sostenutoCaptured = false;
      if (!voice.holdCaptured) {
        voice.lifecycle = Vsc32VoiceLifecycle::release;
        voice.envelopePhase = Vsc32EnvelopePhase::release;
        releaseEnvelope(index);
      }
    }
  }

  void releaseHold(const std::uint8_t channel) noexcept {
    releaseHold(0U, channel);
  }

  void releaseHold(const std::uint8_t port,
                   const std::uint8_t channel) noexcept {
    if (port >= midiPortCount) return;
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.port != port || voice.channel != channel ||
          !voice.holdCaptured ||
          voice.lifecycle == Vsc32VoiceLifecycle::free)
        continue;
      voice.holdCaptured = false;
      if (!voice.sostenutoCaptured) {
        voice.lifecycle = Vsc32VoiceLifecycle::release;
        voice.envelopePhase = Vsc32EnvelopePhase::release;
        releaseEnvelope(index);
      }
    }
  }

  void markReleased(const std::uint64_t noteId) noexcept {
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.noteId != noteId ||
          voice.lifecycle == Vsc32VoiceLifecycle::free)
        continue;
      voice.lifecycle = Vsc32VoiceLifecycle::release;
      voice.envelopePhase = Vsc32EnvelopePhase::release;
      releaseEnvelope(index);
    }
  }

  void markChannelNoteReleased(const std::uint8_t channel,
                                const std::uint8_t note) noexcept {
    markChannelNoteReleased(0U, channel, note);
  }

  void markChannelNoteReleased(const std::uint8_t port,
                               const std::uint8_t channel,
                               const std::uint8_t note) noexcept {
    if (port >= midiPortCount) return;
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.port != port || voice.channel != channel ||
          voice.note != note ||
          voice.lifecycle == Vsc32VoiceLifecycle::free)
        continue;
      voice.lifecycle = Vsc32VoiceLifecycle::release;
      voice.envelopePhase = Vsc32EnvelopePhase::release;
      releaseEnvelope(index);
    }
  }

  void markChannelNoteSustained(const std::uint8_t channel,
                                const std::uint8_t note) noexcept {
    markChannelNoteSustained(0U, channel, note);
  }

  void markChannelNoteSustained(const std::uint8_t port,
                                const std::uint8_t channel,
                                const std::uint8_t note) noexcept {
    if (port >= midiPortCount) return;
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.port != port || voice.channel != channel ||
          voice.note != note ||
          voice.lifecycle != Vsc32VoiceLifecycle::keyDown)
        continue;
      voice.lifecycle = Vsc32VoiceLifecycle::sustained;
      if (!envelopeConfigured_[index])
        voice.envelopePhase = Vsc32EnvelopePhase::decay2;
    }
  }

  void releaseSustained(const std::uint8_t channel) noexcept {
    releaseSustained(0U, channel);
  }

  void releaseSustained(const std::uint8_t port,
                        const std::uint8_t channel) noexcept {
    if (port >= midiPortCount) return;
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.port != port || voice.channel != channel ||
          voice.lifecycle != Vsc32VoiceLifecycle::sustained)
        continue;
      // CC121 resets controller state, so a voice released from a captured
      // Hold/Sostenuto tail must not retain stale capture bits while its
      // release envelope runs.
      voice.holdCaptured = false;
      voice.sostenutoCaptured = false;
      voice.lifecycle = Vsc32VoiceLifecycle::release;
      voice.envelopePhase = Vsc32EnvelopePhase::release;
      releaseEnvelope(index);
    }
  }

  void clearChannel(const std::uint8_t channel) noexcept {
    clearChannel(0U, channel);
  }

  void clearChannel(const std::uint8_t port,
                    const std::uint8_t channel) noexcept {
    if (port >= midiPortCount) return;
    for (std::size_t index = 0U; index < capacity; ++index) {
      if (voices_[index].port != port || voices_[index].channel != channel)
        continue;
      voices_[index] = {};
      envelopes_[index].stop();
      envelopeConfigured_[index] = false;
      cursors_[index].stop();
      cursorConfigured_[index] = false;
    }
  }

  void releaseChannel(const std::uint8_t channel) noexcept {
    releaseChannel(0U, channel);
  }

  void releaseChannel(const std::uint8_t port,
                      const std::uint8_t channel) noexcept {
    if (port >= midiPortCount) return;
    for (std::size_t index = 0U; index < capacity; ++index) {
      auto& voice = voices_[index];
      if (voice.port != port || voice.channel != channel ||
          voice.lifecycle == Vsc32VoiceLifecycle::free)
        continue;
      voice.lifecycle = Vsc32VoiceLifecycle::release;
      voice.envelopePhase = Vsc32EnvelopePhase::release;
      releaseEnvelope(index);
    }
  }

  void free(const std::uint64_t noteId) noexcept {
    for (std::size_t index = 0U; index < capacity; ++index) {
      if (voices_[index].noteId != noteId) continue;
      voices_[index] = {};
      envelopes_[index].stop();
      envelopeConfigured_[index] = false;
      cursors_[index].stop();
      cursorConfigured_[index] = false;
    }
  }

  void reset() noexcept {
    for (std::size_t index = 0U; index < capacity; ++index) {
      voices_[index] = {};
      envelopes_[index].stop();
      envelopeConfigured_[index] = false;
      cursors_[index].stop();
      cursorConfigured_[index] = false;
    }
    nextStartOrder_ = 1U;
    stealCount_ = 0U;
  }

  [[nodiscard]] const Vsc32VoiceStateContract& voice(
      const std::size_t index) const noexcept {
    return voices_[index < capacity ? index : 0U];
  }

  [[nodiscard]] std::size_t activeCount() const noexcept {
    std::size_t count = 0U;
    for (const auto& voice : voices_)
      if (voice.lifecycle != Vsc32VoiceLifecycle::free) ++count;
    return count;
  }

  [[nodiscard]] std::uint64_t stealCount() const noexcept {
    return stealCount_;
  }

private:
  void syncEnvelope(const std::size_t index) noexcept {
    voices_[index].envelopePhase = envelopes_[index].phase();
    voices_[index].envelopeLevel = envelopes_[index].level();
  }

  void syncCursor(const std::size_t index) noexcept {
    voices_[index].samplePhase = cursors_[index].phase();
    voices_[index].sampleDirection = static_cast<std::int8_t>(
        cursors_[index].direction());
    voices_[index].sampleTraversedLoop = cursors_[index].traversedLoop();
    // The cursor mode is immutable after start; preserve it in the record by
    // deriving it from the bound contract's valid mode through the accessor.
    voices_[index].sampleCursorMode = cursors_[index].mode();
  }

  void releaseEnvelope(const std::size_t index) noexcept {
    if (index >= capacity || !envelopeConfigured_[index]) return;
    (void)envelopes_[index].noteOff();
    syncEnvelope(index);
  }

  std::array<Vsc32VoiceStateContract, capacity> voices_{};
  std::array<Vsc32EnvelopeState, capacity> envelopes_{};
  std::array<bool, capacity> envelopeConfigured_{};
  std::array<Vsc32SampleCursor, capacity> cursors_{};
  std::array<bool, capacity> cursorConfigured_{};
  std::uint8_t polyphonyLimit_{static_cast<std::uint8_t>(capacity)};
  std::uint64_t nextStartOrder_{1U};
  std::uint64_t stealCount_{};
};

// Deterministic status projection for the native pool.  This reports voice
// occupancy and the effective ceiling without pretending that occupancy is an
// owner CPU-time measurement; the adaptive CPU law remains a separate gap.
struct Vsc32StatusProjection {
  float synthesisLoad{};
  std::uint16_t effectiveVoiceCapacity{
      static_cast<std::uint16_t>(Vsc32VoiceAllocator::capacity)};
  std::uint16_t activeVoices{};
  bool mmxPath{};
  bool adaptiveLoadControl{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return synthesisLoad >= 0.0F && synthesisLoad <= 1.0F &&
           effectiveVoiceCapacity >= 2U && effectiveVoiceCapacity <=
               Vsc32VoiceAllocator::capacity && activeVoices <=
               effectiveVoiceCapacity;
  }

  [[nodiscard]] static Vsc32StatusProjection capture(
      const Vsc32VoiceAllocator& allocator,
      const bool mmx = false,
      const bool adaptive = false) noexcept {
    const auto effective = static_cast<std::uint16_t>(
        allocator.polyphonyLimit());
    const auto active = static_cast<std::uint16_t>(std::min<std::size_t>(
        allocator.activeCount(), effective));
    return {effective == 0U ? 0.0F : static_cast<float>(active) /
                static_cast<float>(effective),
            effective, active, mmx, adaptive};
  }
};

// Value-only Performance-page budget handoff.  The configured CPU target and
// response window are preserved beside the bounded native occupancy snapshot;
// the owner's private adaptive throttling law remains explicitly external.
struct Vsc32CpuLoadBudgetContract {
  bool limitForwarded{true};
  bool responseWindowForwarded{true};
  bool occupancyBounded{true};
  bool adaptiveLawExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return limitForwarded && responseWindowForwarded && occupancyBounded &&
           adaptiveLawExternal && allocationFree;
  }
};

struct Vsc32CpuLoadBudgetFrame {
  std::uint8_t targetPercent{70};
  std::uint16_t configuredVoiceCapacity{128};
  std::uint16_t effectiveVoiceCapacity{64};
  std::uint16_t activeVoices{};
  std::uint16_t responseTenthsMs{4'535};
  bool adaptiveLawExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return targetPercent <= 100U && configuredVoiceCapacity >= 2U &&
           configuredVoiceCapacity <= 128U && effectiveVoiceCapacity >= 2U &&
           effectiveVoiceCapacity <= configuredVoiceCapacity &&
           activeVoices <= effectiveVoiceCapacity && responseTenthsMs > 0U &&
           adaptiveLawExternal;
  }

  [[nodiscard]] static constexpr Vsc32CpuLoadBudgetFrame capture(
      const Vsc32PerformanceSettings& performance,
      const Vsc32StatusProjection& status) noexcept {
    const auto effective = static_cast<std::uint16_t>(std::min<std::uint16_t>(
        performance.maxPolyphony, status.effectiveVoiceCapacity));
    return {performance.cpuLoadLimitPercent, performance.maxPolyphony,
            effective, static_cast<std::uint16_t>(std::min<std::size_t>(
                status.activeVoices, effective)), performance.responseTenthsMs,
            true};
  }
};

struct Vsc32VoiceCapacityContract {
  std::uint16_t configured{128};
  std::uint16_t effective{128};
  std::uint16_t active{};
  bool adaptiveLoadControl{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return configured >= 2 && configured <= 128 && effective >= 2 &&
           effective <= configured && active <= effective;
  }
};

// GS assign mode controls repeated Note Ons for one note/channel.  SINGLE is
// implemented at the native allocator boundary; the manual leaves the exact
// voice cap for LIMITED-MULTI implementation-specific, so that policy stays
// explicitly external rather than being guessed here.
struct Vsc32AssignModeContract {
  bool singleRepeatedNoteReplacement{true};
  bool limitedMultiProjected{true};
  bool fullMultiProjected{true};
  bool limitedMultiVoiceLimitExternal{true};
  bool drumPartDefaultsToSingle{true};
  bool normalPartDefaultsToLimitedMulti{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return singleRepeatedNoteReplacement && limitedMultiProjected &&
           fullMultiProjected && limitedMultiVoiceLimitExternal &&
           drumPartDefaultsToSingle && normalPartDefaultsToLimitedMulti &&
           allocationFree;
  }
};

struct Vsc32EventSchedulerContract {
  static constexpr std::size_t shortQueueCapacity = 512;
  static constexpr std::size_t longMessageSlots = 128;
  static constexpr std::size_t longMessageBytes = 256;

  std::uint32_t timestampMs{};
  std::uint16_t shortQueueIndex{};
  std::uint8_t longSlotIndex{};
  bool enqueueTimestampAtIngress{true};
  bool drainCutoffInclusive{true};
  bool longMessageCopiedBeforeEnqueue{true};
  bool shortAndLongShareFifoOrder{true};
  bool equalTimestampFifoOrder{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return shortQueueIndex < shortQueueCapacity &&
           longSlotIndex < longMessageSlots && enqueueTimestampAtIngress &&
           drainCutoffInclusive && longMessageCopiedBeforeEnqueue &&
           shortAndLongShareFifoOrder && equalTimestampFifoOrder;
  }
};

struct Vsc32StatusContract {
  float synthesisLoad{};
  std::uint16_t effectiveVoiceCapacity{128};
  std::uint16_t activeVoices{};
  bool mmxPath{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return synthesisLoad >= 0.0F && synthesisLoad <= 1.0F &&
           effectiveVoiceCapacity >= 2 && effectiveVoiceCapacity <= 128 &&
           activeVoices <= effectiveVoiceCapacity;
  }
};

enum class Vsc32LifecycleState : std::uint8_t {
  cold,
  initialized,
  suspended,
  resumed,
  shutdown,
};

struct Vsc32DriverLifecycleContract {
  static constexpr std::uint8_t maximumInstances = 4U;
  Vsc32LifecycleState state{Vsc32LifecycleState::cold};
  std::uint8_t openInstances{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    // The legacy driver owns four 68-byte instance records and rejects a
    // fifth open; the native facade may choose a smaller deliberate limit.
    return openInstances <= maximumInstances &&
           ((state != Vsc32LifecycleState::cold &&
             state != Vsc32LifecycleState::shutdown) ||
            openInstances == 0);
  }
};

enum class Vsc32AudioSampleFormat : std::uint8_t {
  signedInt16,
  float32,
};

struct Vsc32AudioSinkContract {
  std::uint32_t sampleRate{22'050};
  std::uint8_t channels{2};
  Vsc32AudioSampleFormat format{Vsc32AudioSampleFormat::float32};
  bool deterministicPcm{true};
  bool hostDeviceIndependent{true};

  [[nodiscard]] static constexpr bool supportsSampleRate(
      const std::uint32_t rate) noexcept {
    return rate == 11'025 || rate == 22'050 || rate == 44'100;
  }

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto formatValue = static_cast<std::uint8_t>(format);
    return supportsSampleRate(sampleRate) &&
           channels == 2 && formatValue <=
               static_cast<std::uint8_t>(Vsc32AudioSampleFormat::float32) &&
           deterministicPcm && hostDeviceIndependent;
  }
};

struct Vsc32TransportContract {
  static constexpr std::uint32_t maximumTempoUsPerQuarter = 0x00ff'ffffU;

  std::uint8_t smfFormat{};
  std::uint16_t ppqn{96};
  std::uint32_t tempoUsPerQuarter{500'000};
  std::uint64_t elapsedMilliseconds{};
  bool timestampUnitUnsignedMilliseconds{true};
  bool preservesEventOrder{true};
  bool tickToSampleProjection{true};
  bool tickProjectionOverflowRejected{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return (smfFormat == 0 || smfFormat == 1) && ppqn != 0 &&
           tempoUsPerQuarter != 0 &&
           tempoUsPerQuarter <= maximumTempoUsPerQuarter &&
           timestampUnitUnsignedMilliseconds &&
           preservesEventOrder && tickToSampleProjection &&
           tickProjectionOverflowRejected;
  }
};

// Deterministic SMF transport projection. Tick positions remain an
// application/player concern, but the conversion into ADEL sample offsets is
// explicit, integer-based, and rejects arithmetic overflow instead of
// silently wrapping a long song.
class Vsc32TransportTickConverter final {
public:
  [[nodiscard]] static bool ticksToSampleOffset(
      const std::uint64_t ticks, const Vsc32TransportContract& transport,
      const Vsc32SampleRate sampleRate,
      std::uint32_t& sampleOffset) noexcept {
    sampleOffset = 0U;
    if (!transport.valid()) return false;
    std::uint64_t rate = 0U;
    switch (sampleRate) {
      case Vsc32SampleRate::hz11025: rate = 11'025U; break;
      case Vsc32SampleRate::hz22050: rate = 22'050U; break;
      case Vsc32SampleRate::hz44100: rate = 44'100U; break;
    }
    if (rate == 0U ||
        ticks > std::numeric_limits<std::uint64_t>::max() /
                    transport.tempoUsPerQuarter)
      return false;
    const auto tickMicroseconds =
        ticks * static_cast<std::uint64_t>(transport.tempoUsPerQuarter);
    if (tickMicroseconds >
        std::numeric_limits<std::uint64_t>::max() / rate)
      return false;
    const auto sampleNumerator = tickMicroseconds * rate;
    const auto denominator =
        static_cast<std::uint64_t>(transport.ppqn) * 1'000'000ULL;
    const auto samples = sampleNumerator / denominator;
    if (samples > std::numeric_limits<std::uint32_t>::max()) return false;
    sampleOffset = static_cast<std::uint32_t>(samples);
    return true;
  }
};

// Bounded tempo-map projection for SMF playback. Changes are value-only and
// sorted by absolute tick; the converter integrates each tempo segment in one
// checked integer numerator so fractional sample positions are truncated only
// once at the final ADEL boundary.
struct Vsc32TempoChange {
  static constexpr std::uint32_t maximumTempoUsPerQuarter =
      Vsc32TransportContract::maximumTempoUsPerQuarter;

  std::uint64_t tick{};
  std::uint32_t tempoUsPerQuarter{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return tempoUsPerQuarter != 0U &&
           tempoUsPerQuarter <= maximumTempoUsPerQuarter;
  }
};

struct Vsc32TransportTempoMapContract {
  static constexpr std::size_t maximumChanges = 128U;
  static constexpr std::uint32_t maximumTempoUsPerQuarter =
      Vsc32TempoChange::maximumTempoUsPerQuarter;

  bool sortedChanges{true};
  bool tempoValuesBounded{true};
  bool piecewiseProjection{true};
  bool overflowRejected{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return maximumChanges == 128U &&
           maximumTempoUsPerQuarter == 0x00ff'ffffU && sortedChanges &&
           tempoValuesBounded &&
           piecewiseProjection && overflowRejected && allocationFree;
  }
};

class Vsc32TransportTempoMap final {
public:
  [[nodiscard]] static bool ticksToSampleOffset(
      const std::uint64_t targetTick,
      const Vsc32TransportContract& transport,
      const std::span<const Vsc32TempoChange> changes,
      const Vsc32SampleRate sampleRate,
      std::uint32_t& sampleOffset) noexcept {
    sampleOffset = 0U;
    if (!transport.valid() ||
        changes.size() > Vsc32TransportTempoMapContract::maximumChanges)
      return false;
    std::uint64_t rate = 0U;
    switch (sampleRate) {
      case Vsc32SampleRate::hz11025: rate = 11'025U; break;
      case Vsc32SampleRate::hz22050: rate = 22'050U; break;
      case Vsc32SampleRate::hz44100: rate = 44'100U; break;
    }
    if (rate == 0U) return false;
    std::uint64_t previousTick = 0U;
    for (const auto& change : changes) {
      if (!change.valid() || change.tick < previousTick) return false;
      previousTick = change.tick;
    }
    const auto denominator =
        static_cast<std::uint64_t>(transport.ppqn) * 1'000'000ULL;
    std::uint64_t numerator = 0U;
    previousTick = 0U;
    std::uint32_t tempo = transport.tempoUsPerQuarter;
    const auto addSegment = [&](const std::uint64_t ticks,
                                const std::uint32_t segmentTempo) noexcept {
      if (ticks > std::numeric_limits<std::uint64_t>::max() /
                      segmentTempo ||
          ticks * static_cast<std::uint64_t>(segmentTempo) >
              std::numeric_limits<std::uint64_t>::max() / rate)
        return false;
      const auto segment =
          ticks * static_cast<std::uint64_t>(segmentTempo) * rate;
      if (numerator > std::numeric_limits<std::uint64_t>::max() - segment)
        return false;
      numerator += segment;
      return true;
    };
    for (const auto& change : changes) {
      if (change.tick > targetTick) break;
      if (!addSegment(change.tick - previousTick, tempo)) return false;
      previousTick = change.tick;
      tempo = change.tempoUsPerQuarter;
    }
    if (!addSegment(targetTick - previousTick, tempo)) return false;
    const auto samples = numerator / denominator;
    if (samples > std::numeric_limits<std::uint32_t>::max()) return false;
    sampleOffset = static_cast<std::uint32_t>(samples);
    return true;
  }
};

struct Vsc32ADELApiContract {
  std::uint16_t apiMajor{2};
  std::uint16_t apiMinor{};
  bool probeBeforePrepare{true};
  bool prepareOffAudioThread{true};
  bool immutablePublication{true};
  bool preallocatedRender{true};
  bool renderNoAllocation{true};
  bool renderNoLocksOrIo{true};
  bool renderNoExceptions{true};
  bool renderNoParsing{true};
  bool renderNoHashing{true};
  bool renderNoLogging{true};
  bool resetNoAllocation{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return apiMajor == 2 && probeBeforePrepare && prepareOffAudioThread &&
           immutablePublication && preallocatedRender && renderNoAllocation &&
           renderNoLocksOrIo && renderNoExceptions && renderNoParsing &&
           renderNoHashing && renderNoLogging && resetNoAllocation;
  }
};

// Exported VSC API operations recovered from the client/shim surface.  The
// addresses are intentionally not exposed here: ADEL consumers need the
// operation contract, not a legacy module's loader layout.  Keep the table
// explicit so a newly documented operation cannot be silently omitted from
// the aggregate contract.
enum class Vsc32ApiOperation : std::uint8_t {
  initialize,
  shutdown,
  shortMessage,
  longMessage,
  waveOutputOpenClose,
  waveOutputBuffering,
  offlineRender,
  configurationGetSet,
  receiveMaskConfiguration,
  deviceEnumeration,
  muteAndMasterVolume,
  toneAndPartQueries,
  synthStatus,
  polyphonyGetter,
  zoneResolution,
  sampleDescriptorResolution,
  gainRamp,
  winMmDriverIngress,
  directSoundOutputBoundary,
  controlPanelOperations,
  playerTransportOperations,
};

inline constexpr std::array<Vsc32ApiOperation, 21U> vsc32ApiOperations{{
    Vsc32ApiOperation::initialize,
    Vsc32ApiOperation::shutdown,
    Vsc32ApiOperation::shortMessage,
    Vsc32ApiOperation::longMessage,
    Vsc32ApiOperation::waveOutputOpenClose,
    Vsc32ApiOperation::waveOutputBuffering,
    Vsc32ApiOperation::offlineRender,
    Vsc32ApiOperation::configurationGetSet,
    Vsc32ApiOperation::receiveMaskConfiguration,
    Vsc32ApiOperation::deviceEnumeration,
    Vsc32ApiOperation::muteAndMasterVolume,
    Vsc32ApiOperation::toneAndPartQueries,
    Vsc32ApiOperation::synthStatus,
    Vsc32ApiOperation::polyphonyGetter,
    Vsc32ApiOperation::zoneResolution,
    Vsc32ApiOperation::sampleDescriptorResolution,
    Vsc32ApiOperation::gainRamp,
    Vsc32ApiOperation::winMmDriverIngress,
    Vsc32ApiOperation::directSoundOutputBoundary,
    Vsc32ApiOperation::controlPanelOperations,
    Vsc32ApiOperation::playerTransportOperations,
}};

[[nodiscard]] constexpr bool vsc32ApiOperationTableUnique() noexcept {
  for (std::size_t index = 0U; index < vsc32ApiOperations.size(); ++index)
    for (std::size_t other = index + 1U; other < vsc32ApiOperations.size();
         ++other)
      if (vsc32ApiOperations[index] == vsc32ApiOperations[other]) return false;
  return true;
}

static_assert(vsc32ApiOperations.size() == 21U);
static_assert(vsc32ApiOperationTableUnique());

struct Vsc32ApiSurfaceContract {
  bool initialize{true};
  bool shutdown{true};
  bool shortMessage{true};
  bool longMessage{true};
  bool waveOutputOpenClose{true};
  bool waveOutputBuffering{true};
  bool offlineRender{true};
  bool configurationGetSet{true};
  bool receiveMaskConfiguration{true};
  bool deviceEnumeration{true};
  bool muteAndMasterVolume{true};
  bool toneAndPartQueries{true};
  bool synthStatus{true};
  bool polyphonyGetter{true};
  bool zoneResolution{true};
  bool sampleDescriptorResolution{true};
  bool gainRamp{true};
  // Host/application boundaries remain outside deterministic ADEL rendering.
  bool winMmDriverIngress{true};
  bool directSoundOutputBoundary{true};
  bool controlPanelOperations{true};
  bool playerTransportOperations{true};

  [[nodiscard]] constexpr bool operationEnabled(
      const Vsc32ApiOperation operation) const noexcept {
    switch (operation) {
      case Vsc32ApiOperation::initialize: return initialize;
      case Vsc32ApiOperation::shutdown: return shutdown;
      case Vsc32ApiOperation::shortMessage: return shortMessage;
      case Vsc32ApiOperation::longMessage: return longMessage;
      case Vsc32ApiOperation::waveOutputOpenClose: return waveOutputOpenClose;
      case Vsc32ApiOperation::waveOutputBuffering: return waveOutputBuffering;
      case Vsc32ApiOperation::offlineRender: return offlineRender;
      case Vsc32ApiOperation::configurationGetSet: return configurationGetSet;
      case Vsc32ApiOperation::receiveMaskConfiguration:
        return receiveMaskConfiguration;
      case Vsc32ApiOperation::deviceEnumeration: return deviceEnumeration;
      case Vsc32ApiOperation::muteAndMasterVolume:
        return muteAndMasterVolume;
      case Vsc32ApiOperation::toneAndPartQueries: return toneAndPartQueries;
      case Vsc32ApiOperation::synthStatus: return synthStatus;
      case Vsc32ApiOperation::polyphonyGetter: return polyphonyGetter;
      case Vsc32ApiOperation::zoneResolution: return zoneResolution;
      case Vsc32ApiOperation::sampleDescriptorResolution:
        return sampleDescriptorResolution;
      case Vsc32ApiOperation::gainRamp: return gainRamp;
      case Vsc32ApiOperation::winMmDriverIngress: return winMmDriverIngress;
      case Vsc32ApiOperation::directSoundOutputBoundary:
        return directSoundOutputBoundary;
      case Vsc32ApiOperation::controlPanelOperations:
        return controlPanelOperations;
      case Vsc32ApiOperation::playerTransportOperations:
        return playerTransportOperations;
    }
    return false;
  }

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (vsc32ApiOperations.size() != 21U) return false;
    for (const auto operation : vsc32ApiOperations)
      if (!operationEnabled(operation)) return false;
    return initialize && shutdown && shortMessage && longMessage &&
           waveOutputOpenClose && waveOutputBuffering && offlineRender &&
           configurationGetSet && receiveMaskConfiguration &&
           deviceEnumeration && muteAndMasterVolume && toneAndPartQueries &&
           synthStatus && polyphonyGetter && zoneResolution &&
            sampleDescriptorResolution && gainRamp && winMmDriverIngress &&
            directSoundOutputBoundary && controlPanelOperations &&
            playerTransportOperations;
  }
};

// ADEL exposes SysEx to the protocol reducer, while the current realtime
// audible alpha keeps protocol bytes out of the MIDI-1 renderer.  Keep that
// split explicit, including the direct-reducer bounds check and projection
// cache path, so the descriptor cannot imply complete state-to-voice parity.
struct Vsc32EventIngressContract {
  bool midi1ToRenderer{true};
  bool sysexToStateReducer{true};
  // Raw SysEx bytes stay out of the MIDI-1 voice path, but mapped GS/GM
  // state is still projected into typed renderer/value frames below.
  bool typedSysexToRenderer{true};
  bool sysexToRenderer{false};
  bool malformedMidiRejected{true};
  bool midi1ShapeValidation{true};
  bool directReducerBoundsValidation{true};
  bool multiByteReducerPreflight{true};
  bool sysexReducerProjectionCache{true};
  bool unsupportedEventsReported{true};
  bool receiveMaskFiltering{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return midi1ToRenderer && sysexToStateReducer && typedSysexToRenderer &&
           !sysexToRenderer &&
           malformedMidiRejected && midi1ShapeValidation &&
           directReducerBoundsValidation && multiByteReducerPreflight &&
           sysexReducerProjectionCache &&
           unsupportedEventsReported &&
           receiveMaskFiltering;
  }

  [[nodiscard]] constexpr bool rendererAccepts(const EventType type) const noexcept {
    return midi1ToRenderer && type == EventType::midi1;
  }

  // Typed SysEx projections are renderer-facing ADEL values, not raw MIDI
  // voice commands. This query makes that distinction explicit to adapters.
  [[nodiscard]] constexpr bool typedRendererAccepts(
      const EventType type) const noexcept {
    return rendererAccepts(type) ||
           (typedSysexToRenderer && type == EventType::sysex);
  }

  [[nodiscard]] constexpr bool reducerAccepts(const EventType type) const noexcept {
    return sysexToStateReducer &&
           (type == EventType::midi1 || type == EventType::sysex);
  }
};

// Typed, allocation-free classification for protocol messages that the
// reducer already accepts.  This is deliberately a state/protocol boundary:
// the current audible renderer still rejects SysEx, so classification must
// not be mistaken for a renderer-join or a claim of waveform parity.
enum class Vsc32SysExProjectionKind : std::uint8_t {
  invalid,
  universalReset,
  universalRealtime,
  universalParameterList,
  universalScaleTuning,
  global,
  part,
  drum,
  mixed,
  unsupported,
};

// The recovered VSC32 universal-real-time handler has three scalar 04
// destinations with stable wire shapes. The protocol frame is retained even
// after the reducer applies the values, because the eventual voice/audio join
// remains a separate capability boundary.
enum class Vsc32UniversalRealtimeControlKind : std::uint8_t {
  invalid,
  masterLevel,
  masterFineTune,
  masterCoarseTune,
  noOp,
};

struct Vsc32UniversalRealtimeControlFrame {
  Vsc32UniversalRealtimeControlKind kind{
      Vsc32UniversalRealtimeControlKind::invalid};
  std::uint8_t device{};
  std::uint16_t value14{};
  std::uint8_t value7{};
  std::uint16_t payloadBytes{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (device != 0x7fU && device != 0x10U) return false;
    switch (kind) {
      case Vsc32UniversalRealtimeControlKind::masterLevel:
      case Vsc32UniversalRealtimeControlKind::masterCoarseTune:
        return value7 < 128U;
      case Vsc32UniversalRealtimeControlKind::masterFineTune:
        return value14 < 0x4000U;
      case Vsc32UniversalRealtimeControlKind::noOp:
        return value7 < 128U && payloadBytes > 0U && payloadBytes <= 253U;
      case Vsc32UniversalRealtimeControlKind::invalid:
        return false;
    }
    return false;
  }
};

struct Vsc32UniversalRealtimeStateContract {
  bool masterLevelApplied{true};
  bool masterFineTuneApplied{true};
  bool masterCoarseTuneApplied{true};
  bool noOpSubcommandsConsumed{true};
  bool deviceBroadcastBound{true};
  bool sourceModuleBound{true};
  bool rawValueDomainPreserved{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return masterLevelApplied && masterFineTuneApplied &&
           masterCoarseTuneApplied && noOpSubcommandsConsumed &&
           deviceBroadcastBound &&
           sourceModuleBound && rawValueDomainPreserved && allocationFree;
  }
};

enum class Vsc32UniversalParameterListKind : std::uint8_t {
  invalid,
  reverb,
  chorus,
};

struct Vsc32UniversalParameterPair {
  std::uint8_t selector{};
  std::uint8_t value{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return selector < 128U && value < 128U;
  }
};

// Universal real-time 04/05 global-parameter-control lists.  The VSC handler
// accepts the fixed 01 01 01 envelope, then a little-endian list id followed
// by selector/value pairs.  Keep the bounded pair stream and raw values in an
// ADEL-owned frame; only the recovered macro selector semantics are interpreted
// here, while private effect-field names remain outside the contract.
struct Vsc32UniversalParameterListFrame {
  static constexpr std::size_t capacity = 64U;
  std::uint8_t device{};
  Vsc32UniversalParameterListKind kind{
      Vsc32UniversalParameterListKind::invalid};
  std::uint16_t listId{};
  std::array<Vsc32UniversalParameterPair, capacity> pairs{};
  std::uint8_t pairCount{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if ((device != 0x7fU && device != 0x10U) ||
        (kind != Vsc32UniversalParameterListKind::reverb &&
         kind != Vsc32UniversalParameterListKind::chorus) ||
        (kind == Vsc32UniversalParameterListKind::reverb && listId != 0x0101U) ||
        (kind == Vsc32UniversalParameterListKind::chorus && listId != 0x0102U) ||
        pairCount > capacity)
      return false;
    for (std::size_t index = 0U; index < pairCount; ++index)
      if (!pairs[index].valid()) return false;
    return true;
  }
};

struct Vsc32UniversalParameterListContract {
  bool reverbListMapped{true};
  bool chorusListMapped{true};
  bool littleEndianListId{true};
  bool pairOrderPreserved{true};
  bool unknownSelectorsConsumed{true};
  bool macroBoundsPreserved{true};
  bool deviceBroadcastBound{true};
  bool sourceModuleBound{true};
  bool rawValuesPreserved{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return reverbListMapped && chorusListMapped && littleEndianListId &&
           pairOrderPreserved && unknownSelectorsConsumed &&
           macroBoundsPreserved && deviceBroadcastBound && sourceModuleBound &&
           rawValuesPreserved && allocationFree;
  }
};

[[nodiscard]] inline Vsc32UniversalParameterListFrame
decodeVsc32UniversalParameterList(
    const std::span<const std::uint8_t> bytes) noexcept {
  Vsc32UniversalParameterListFrame result;
  if (bytes.empty()) return result;
  std::span<const std::uint8_t> body = bytes;
  if (bytes.front() == 0xf0U) {
    if (bytes.size() < 3U || bytes.back() != 0xf7U) return result;
    body = bytes.subspan(1U, bytes.size() - 2U);
  } else if (bytes.back() == 0xf7U) {
    body = bytes.first(bytes.size() - 1U);
  }
  // 7F device 04 05 + 01 01 01 selector + little-endian list id.
  if (body.size() < 9U || body[0] != 0x7fU ||
      (body[1] != 0x7fU && body[1] != 0x10U) || body[2] != 0x04U ||
      body[3] != 0x05U || body[4] != 0x01U || body[5] != 0x01U ||
      body[6] != 0x01U)
    return result;
  for (const auto value : body)
    if (value >= 0x80U) return result;
  result.device = body[1];
  result.listId = static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(body[7]) |
      (static_cast<std::uint16_t>(body[8]) << 8U));
  if (result.listId == 0x0101U)
    result.kind = Vsc32UniversalParameterListKind::reverb;
  else if (result.listId == 0x0102U)
    result.kind = Vsc32UniversalParameterListKind::chorus;
  else
    return {};
  const auto payload = body.size() - 9U;
  if ((payload & 1U) != 0U || payload / 2U > result.capacity) return {};
  result.pairCount = static_cast<std::uint8_t>(payload / 2U);
  for (std::size_t index = 0U; index < result.pairCount; ++index)
    result.pairs[index] = {body[9U + index * 2U],
                           body[10U + index * 2U]};
  return result.valid() ? result : Vsc32UniversalParameterListFrame{};
}

// Universal non-real-time 08/08 is the owner's all-part scale/octave tuning
// write. Retain the exact twelve raw 7-bit values and accepted device gate;
// the reducer applies them to every part in the addressed module(s), while
// the eventual voice/audio cents conversion remains a separate join.
struct Vsc32UniversalScaleTuningFrame {
  std::uint8_t device{};
  std::array<std::uint8_t, 12> values{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return (device == 0x7fU || device == 0x10U) &&
           std::all_of(values.begin(), values.end(),
                       [](const std::uint8_t value) { return value < 128U; });
  }
};

struct Vsc32UniversalScaleTuningStateContract {
  bool allPartsApplied{true};
  bool deviceBroadcastBound{true};
  bool sourceModuleBound{true};
  bool rawValueDomainPreserved{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return allPartsApplied && deviceBroadcastBound && sourceModuleBound &&
           rawValueDomainPreserved && allocationFree;
  }
};

// The recovered GS part table contains a contiguous 16-byte flag block at
// 40 1p 03..12.  Several entries are still semantically unnamed in the
// evidence, so preserve their exact wire values and part identity without
// inventing field meanings.  This is a value-only ADEL handoff; consumers may
// bind individual meanings once destination-native evidence is available.
struct Vsc32PartFlagBlockContract {
  static constexpr std::size_t byteCount = 16U;
  bool rawBytesForwarded{true};
  bool reducerRawStateBound{true};
  bool writtenMaskPreserved{true};
  bool contiguousAddressBounded{true};
  bool sourceIdentityPreserved{true};
  bool unnamedFieldsRemainOpaque{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return byteCount == 16U && rawBytesForwarded && reducerRawStateBound &&
           writtenMaskPreserved &&
           contiguousAddressBounded && sourceIdentityPreserved &&
           unnamedFieldsRemainOpaque && allocationFree;
  }
};

struct Vsc32PartFlagBlockFrame {
  std::uint8_t device{};
  std::uint8_t sourcePort{};
  std::uint8_t module{};
  std::uint8_t partChannel{};
  std::uint8_t count{};
  std::array<std::uint8_t, Vsc32PartFlagBlockContract::byteCount> raw{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return device < 128U && sourcePort < midiPortCount &&
           module < midiPortCount && partChannel < midiChannelCount &&
           count > 0U && count <= raw.size() &&
           std::all_of(raw.begin(), raw.begin() + count,
                       [](const std::uint8_t value) { return value < 128U; });
  }
};

[[nodiscard]] inline Vsc32PartFlagBlockFrame decodeVsc32PartFlagBlock(
    const std::span<const std::uint8_t> bytes, const std::size_t sourcePort,
    const std::size_t module) noexcept {
  Vsc32PartFlagBlockFrame result;
  if (sourcePort >= midiPortCount || module >= midiPortCount) return result;
  const auto decoded = gehenna::adel::decodeRolandGsDt1(bytes);
  if (!decoded.ok() || decoded.message.address.high != 0x40U ||
      decoded.message.address.middle < 0x10U ||
      decoded.message.address.middle > 0x1fU ||
      decoded.message.address.low < 0x03U ||
      decoded.message.address.low > 0x12U || decoded.message.data.empty() ||
      decoded.message.data.size() > Vsc32PartFlagBlockContract::byteCount ||
      static_cast<std::size_t>(decoded.message.address.low) +
              decoded.message.data.size() - 1U >
          0x12U)
    return result;
  result.device = decoded.message.deviceId;
  result.sourcePort = static_cast<std::uint8_t>(sourcePort);
  result.module = static_cast<std::uint8_t>(module);
  const auto block = static_cast<std::uint8_t>(
      decoded.message.address.middle & 0x0fU);
  result.partChannel = block == 0U
      ? 9U
      : static_cast<std::uint8_t>(block <= 9U ? block - 1U : block);
  result.count = static_cast<std::uint8_t>(decoded.message.data.size());
  for (std::size_t index = 0U; index < decoded.message.data.size(); ++index)
    result.raw[index] = decoded.message.data[index];
  return result.valid() ? result : Vsc32PartFlagBlockFrame{};
}

// The neighboring 40 1p 10..1F table is a per-part voice-reserve vector. Its
// recovered writer exposes a bounded byte sequence, but not stable meanings
// for each slot. Preserve the vector and destination identity as an opaque
// value-only ADEL handoff until an owner-backed consumer is available.
struct Vsc32VoiceReserveContract {
  static constexpr std::size_t byteCount = 16U;
  bool rawBytesForwarded{true};
  bool reducerRawStateBound{true};
  bool writtenMaskPreserved{true};
  bool contiguousAddressBounded{true};
  bool sourceIdentityPreserved{true};
  bool unnamedSlotsRemainOpaque{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return byteCount == 16U && rawBytesForwarded && reducerRawStateBound &&
           writtenMaskPreserved &&
           contiguousAddressBounded && sourceIdentityPreserved &&
           unnamedSlotsRemainOpaque && allocationFree;
  }
};

struct Vsc32VoiceReserveFrame {
  std::uint8_t device{};
  std::uint8_t sourcePort{};
  std::uint8_t module{};
  std::uint8_t partChannel{};
  std::uint8_t count{};
  std::array<std::uint8_t, Vsc32VoiceReserveContract::byteCount> raw{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return device < 128U && sourcePort < midiPortCount &&
           module < midiPortCount && partChannel < midiChannelCount &&
           count > 0U && count <= raw.size() &&
           std::all_of(raw.begin(), raw.begin() + count,
                       [](const std::uint8_t value) { return value < 128U; });
  }
};

[[nodiscard]] inline Vsc32VoiceReserveFrame decodeVsc32VoiceReserve(
    const std::span<const std::uint8_t> bytes, const std::size_t sourcePort,
    const std::size_t module) noexcept {
  Vsc32VoiceReserveFrame result;
  if (sourcePort >= midiPortCount || module >= midiPortCount) return result;
  const auto decoded = gehenna::adel::decodeRolandGsDt1(bytes);
  if (!decoded.ok() || decoded.message.address.high != 0x40U ||
      decoded.message.address.middle < 0x10U ||
      decoded.message.address.middle > 0x1fU ||
      decoded.message.address.low < 0x10U ||
      decoded.message.address.low > 0x1fU || decoded.message.data.empty() ||
      decoded.message.data.size() > Vsc32VoiceReserveContract::byteCount ||
      static_cast<std::size_t>(decoded.message.address.low) +
              decoded.message.data.size() - 1U >
          0x1fU)
    return result;
  result.device = decoded.message.deviceId;
  result.sourcePort = static_cast<std::uint8_t>(sourcePort);
  result.module = static_cast<std::uint8_t>(module);
  const auto block = static_cast<std::uint8_t>(
      decoded.message.address.middle & 0x0fU);
  result.partChannel = block == 0U
      ? 9U
      : static_cast<std::uint8_t>(block <= 9U ? block - 1U : block);
  result.count = static_cast<std::uint8_t>(decoded.message.data.size());
  for (std::size_t index = 0U; index < decoded.message.data.size(); ++index)
    result.raw[index] = decoded.message.data[index];
  return result.valid() ? result : Vsc32VoiceReserveFrame{};
}

[[nodiscard]] inline Vsc32UniversalRealtimeControlFrame
decodeVsc32UniversalRealtimeControl(
    const std::span<const std::uint8_t> bytes) noexcept {
  Vsc32UniversalRealtimeControlFrame result;
  if (bytes.empty()) return result;
  std::span<const std::uint8_t> body = bytes;
  if (bytes.front() == 0xf0U) {
    if (bytes.size() < 3U || bytes.back() != 0xf7U) return result;
    body = bytes.subspan(1U, bytes.size() - 2U);
  } else if (bytes.back() == 0xf7U) {
    body = bytes.first(bytes.size() - 1U);
  }
  if (body.size() < 4U || body[0] != 0x7fU ||
      (body[1] != 0x7fU && body[1] != 0x10U) ||
      (body[2] != 0x04U && body[2] != 0x0aU))
    return result;
  for (const auto value : body)
    if (value >= 0x80U) return result;
  result.device = body[1];
  if (body[2] == 0x0aU) {
    if (body.size() < 4U) return {};
    result.kind = Vsc32UniversalRealtimeControlKind::noOp;
    result.value7 = body[3];
    result.payloadBytes = static_cast<std::uint16_t>(body.size() - 3U);
    return result.valid() ? result : Vsc32UniversalRealtimeControlFrame{};
  }
  if (body[2] != 0x04U) return {};
  switch (body[3]) {
    case 0x01U:
      if (body.size() != 5U) return {};
      result.kind = Vsc32UniversalRealtimeControlKind::masterLevel;
      result.value7 = body[4];
      result.payloadBytes = 2U;
      break;
    case 0x03U:
      if (body.size() != 6U) return {};
      result.kind = Vsc32UniversalRealtimeControlKind::masterFineTune;
      result.value14 = static_cast<std::uint16_t>(
          (static_cast<std::uint16_t>(body[4]) << 7U) | body[5]);
      result.payloadBytes = 3U;
      break;
    case 0x04U:
      if (body.size() != 5U) return {};
      result.kind = Vsc32UniversalRealtimeControlKind::masterCoarseTune;
      result.value7 = body[4];
      result.payloadBytes = 2U;
      break;
    default:
      return {};
  }
  return result.valid() ? result : Vsc32UniversalRealtimeControlFrame{};
}

[[nodiscard]] inline Vsc32UniversalScaleTuningFrame
decodeVsc32UniversalScaleTuning(
    const std::span<const std::uint8_t> bytes) noexcept {
  Vsc32UniversalScaleTuningFrame result;
  if (bytes.empty()) return result;
  std::span<const std::uint8_t> body = bytes;
  if (bytes.front() == 0xf0U) {
    if (bytes.size() < 3U || bytes.back() != 0xf7U) return result;
    body = bytes.subspan(1U, bytes.size() - 2U);
  } else if (bytes.back() == 0xf7U) {
    body = bytes.first(bytes.size() - 1U);
  }
  if (body.size() != 16U || body[0] != 0x7eU ||
      (body[1] != 0x7fU && body[1] != 0x10U) || body[2] != 0x08U ||
      body[3] != 0x08U)
    return result;
  result.device = body[1];
  for (std::size_t index = 0U; index < result.values.size(); ++index) {
    if (body[index + 4U] >= 0x80U) return {};
    result.values[index] = body[index + 4U];
  }
  return result.valid() ? result : Vsc32UniversalScaleTuningFrame{};
}

struct Vsc32SysExProjectionContract {
  bool typedProjection{true};
  bool addressRegionClassification{true};
  bool addressSpanClassification{true};
  bool universalResetClassification{true};
  bool universalRealtimeClassification{true};
  bool rendererJoinDistinct{true};
  bool allocationFree{true};
  bool boundedDataCount{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return typedProjection && addressRegionClassification &&
           addressSpanClassification &&
           universalResetClassification && universalRealtimeClassification &&
           rendererJoinDistinct &&
           allocationFree && boundedDataCount;
  }
};

struct Vsc32SysExProjectionResult {
  Vsc32SysExProjectionKind kind{Vsc32SysExProjectionKind::invalid};
  RolandDt1DecodeStatus decodeStatus{
      RolandDt1DecodeStatus::invalidFraming};
  GsAddress address{};
  GsAddress endAddress{};
  std::uint16_t dataBytes{};
  std::uint16_t mappedDataBytes{};
  std::uint16_t unsupportedDataBytes{};
  bool reducerAccepted{};
  bool rendererJoinable{};
  Vsc32UniversalRealtimeControlFrame universalRealtime{};
  Vsc32UniversalParameterListFrame universalParameterList{};
  Vsc32UniversalScaleTuningFrame universalScaleTuning{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto kindValid = static_cast<std::uint8_t>(kind) <=
        static_cast<std::uint8_t>(Vsc32SysExProjectionKind::unsupported);
    const auto statusValid = static_cast<std::uint8_t>(decodeStatus) <=
        static_cast<std::uint8_t>(RolandDt1DecodeStatus::invalidChecksum);
    if (!kindValid || !statusValid || rendererJoinable ||
        kind == Vsc32SysExProjectionKind::invalid)
      return false;
    if (mappedDataBytes > dataBytes || unsupportedDataBytes > dataBytes ||
        mappedDataBytes > dataBytes - unsupportedDataBytes ||
        mappedDataBytes + unsupportedDataBytes != dataBytes)
      return false;
    if (kind == Vsc32SysExProjectionKind::universalReset)
      return reducerAccepted && dataBytes == 0U;
    if (kind == Vsc32SysExProjectionKind::universalRealtime)
      return reducerAccepted && universalRealtime.valid() && dataBytes > 0U &&
             mappedDataBytes == dataBytes && unsupportedDataBytes == 0U;
    if (kind == Vsc32SysExProjectionKind::universalParameterList)
      return reducerAccepted && universalParameterList.valid() &&
             dataBytes > 0U && mappedDataBytes == dataBytes &&
             unsupportedDataBytes == 0U;
    if (kind == Vsc32SysExProjectionKind::universalScaleTuning)
      return reducerAccepted && universalScaleTuning.valid() &&
             dataBytes == 12U && mappedDataBytes == dataBytes &&
             unsupportedDataBytes == 0U;
    if (kind == Vsc32SysExProjectionKind::global ||
        kind == Vsc32SysExProjectionKind::part ||
        kind == Vsc32SysExProjectionKind::drum)
      return reducerAccepted && decodeStatus == RolandDt1DecodeStatus::ok &&
             dataBytes > 0U;
    if (kind == Vsc32SysExProjectionKind::mixed)
      return reducerAccepted && decodeStatus == RolandDt1DecodeStatus::ok &&
             dataBytes > 0U && mappedDataBytes > 0U &&
             unsupportedDataBytes <= dataBytes;
    // Unsupported messages are still a valid diagnostic classification.  A
    // syntactically valid GS/DT1 message may be outside the reducer's mapped
    // address regions, while non-Roland/non-GS traffic is rejected earlier.
    return !reducerAccepted || decodeStatus == RolandDt1DecodeStatus::ok;
  }
};

[[nodiscard]] inline Vsc32SysExProjectionResult classifyVsc32SysEx(
    const std::span<const std::uint8_t> bytes) noexcept {
  Vsc32SysExProjectionResult result;
  if (bytes.empty()) return result;

  // Mirror the reducer's accepted framing without exposing its private
  // helper: F0...F7, an unframed body, and an unframed body with trailing F7.
  std::span<const std::uint8_t> body = bytes;
  if (bytes.front() == 0xf0U) {
    if (bytes.size() < 3U || bytes.back() != 0xf7U) return result;
    body = bytes.subspan(1U, bytes.size() - 2U);
  } else if (bytes.back() == 0xf7U) {
    body = bytes.first(bytes.size() - 1U);
  }
  if (body.size() == 4U && body[0] == 0x7eU && body[2] == 0x09U &&
      (body[3] == 0x01U || body[3] == 0x03U)) {
    result.kind = Vsc32SysExProjectionKind::universalReset;
    result.decodeStatus = RolandDt1DecodeStatus::notRoland;
    result.reducerAccepted = true;
    return result;
  }

  const auto universalRealtime =
      decodeVsc32UniversalRealtimeControl(bytes);
  if (universalRealtime.valid()) {
    result.kind = Vsc32SysExProjectionKind::universalRealtime;
    result.decodeStatus = RolandDt1DecodeStatus::notRoland;
    result.dataBytes = universalRealtime.kind ==
            Vsc32UniversalRealtimeControlKind::noOp
        ? universalRealtime.payloadBytes
        : (universalRealtime.kind ==
                   Vsc32UniversalRealtimeControlKind::masterFineTune
               ? 2U
               : 1U);
    result.mappedDataBytes = result.dataBytes;
    result.universalRealtime = universalRealtime;
    // The reducer applies this typed global state boundary; audio dispatch
    // remains separately deferred until owner voice consumption is proven.
    result.reducerAccepted = true;
    return result;
  }
  const auto universalParameterList =
      decodeVsc32UniversalParameterList(bytes);
  if (universalParameterList.valid()) {
    result.kind = Vsc32SysExProjectionKind::universalParameterList;
    result.decodeStatus = RolandDt1DecodeStatus::notRoland;
    // Preserve the complete 04/05 envelope after the universal header; the
    // typed frame separately exposes the bounded selector/value pair count.
    result.dataBytes = static_cast<std::uint16_t>(
        std::min<std::size_t>(body.size() - 4U, 0xffffU));
    result.mappedDataBytes = result.dataBytes;
    result.universalParameterList = universalParameterList;
    result.reducerAccepted = true;
    return result;
  }
  const auto universalScaleTuning = decodeVsc32UniversalScaleTuning(bytes);
  if (universalScaleTuning.valid()) {
    result.kind = Vsc32SysExProjectionKind::universalScaleTuning;
    result.decodeStatus = RolandDt1DecodeStatus::notRoland;
    result.dataBytes = 12U;
    result.mappedDataBytes = result.dataBytes;
    result.universalScaleTuning = universalScaleTuning;
    // The reducer applies this all-part state boundary; voice/audio cents
    // conversion remains a distinct deferred dispatch concern.
    result.reducerAccepted = true;
    return result;
  }

  const auto decoded = gehenna::adel::decodeRolandGsDt1(bytes);
  result.decodeStatus = decoded.status;
  if (!decoded.ok()) {
    if (decoded.status == RolandDt1DecodeStatus::notRoland ||
        decoded.status == RolandDt1DecodeStatus::notGsModel ||
        decoded.status == RolandDt1DecodeStatus::notDataSet1)
      result.kind = Vsc32SysExProjectionKind::unsupported;
    return result;
  }

  result.address = decoded.message.address;
  result.dataBytes = static_cast<std::uint16_t>(
      std::min<std::size_t>(decoded.message.data.size(), 0xffffU));
  result.reducerAccepted = true;
  const auto regionFor = [](const GsAddress address) constexpr noexcept {
    const auto oppositeSide = address.high == 0x50U || address.high == 0x51U;
    const auto normalizedHigh = static_cast<std::uint8_t>(
        oppositeSide ? address.high - 0x10U : address.high);
    if (normalizedHigh == 0x41U)
      return Vsc32SysExProjectionKind::drum;
    if (normalizedHigh != 0x40U)
      return Vsc32SysExProjectionKind::unsupported;
    if ((address.middle >= 0x10U && address.middle <= 0x1fU) ||
        (address.middle >= 0x40U && address.middle <= 0x4fU))
      return Vsc32SysExProjectionKind::part;
    if (address.middle <= 0x02U)
      return Vsc32SysExProjectionKind::global;
    return Vsc32SysExProjectionKind::unsupported;
  };
  result.kind = regionFor(result.address);
  auto address = result.address;
  for (const auto value : decoded.message.data) {
    (void)value;
    const auto region = regionFor(address);
    if (region == Vsc32SysExProjectionKind::unsupported)
      ++result.unsupportedDataBytes;
    else
      ++result.mappedDataBytes;
    if (region != result.kind && result.kind != Vsc32SysExProjectionKind::mixed)
      result.kind = Vsc32SysExProjectionKind::mixed;
    address = gehenna::adel::incrementGsAddress(address);
  }
  result.endAddress = address;
  return result;
}

// Address-target metadata for a post-reducer SysEx frame. A classified
// message can update a global module, a concrete GS part, or a drum-map key;
// retaining that target prevents a renderer consumer from defaulting every
// protocol write to port/channel zero.
enum class Vsc32SysExTargetKind : std::uint8_t {
  none,
  reset,
  global,
  part,
  drum,
  mixed,
};

struct Vsc32SysExTargetFrame {
  Vsc32SysExTargetKind kind{Vsc32SysExTargetKind::none};
  std::uint8_t sourcePort{};
  std::uint8_t module{};
  std::uint8_t partChannel{};
  std::uint8_t drumMap{};
  std::uint8_t drumNote{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (sourcePort >= midiPortCount || module >= midiPortCount) return false;
    switch (kind) {
      case Vsc32SysExTargetKind::none:
      case Vsc32SysExTargetKind::reset:
      case Vsc32SysExTargetKind::global:
      case Vsc32SysExTargetKind::mixed:
        return true;
      case Vsc32SysExTargetKind::part:
        return partChannel < midiChannelCount;
      case Vsc32SysExTargetKind::drum:
        return drumMap < gsDrumMapCount && drumNote < gsDrumKeyCount;
    }
    return false;
  }
};

[[nodiscard]] inline Vsc32SysExTargetFrame makeVsc32SysExTargetFrame(
    const Vsc32SysExProjectionResult& projection,
    const std::size_t sourcePort,
    const std::size_t module) noexcept {
  Vsc32SysExTargetFrame result;
  if (sourcePort >= midiPortCount || module >= midiPortCount) return result;
  result.sourcePort = static_cast<std::uint8_t>(sourcePort);
  result.module = static_cast<std::uint8_t>(module);
  if (!projection.valid()) return result;
  if (projection.kind == Vsc32SysExProjectionKind::universalReset) {
    result.kind = Vsc32SysExTargetKind::reset;
    return result;
  }
  if (projection.kind == Vsc32SysExProjectionKind::universalRealtime) {
    result.kind = Vsc32SysExTargetKind::global;
    return result;
  }
  if (projection.kind == Vsc32SysExProjectionKind::universalParameterList) {
    result.kind = Vsc32SysExTargetKind::global;
    return result;
  }
  if (projection.kind == Vsc32SysExProjectionKind::universalScaleTuning) {
    result.kind = Vsc32SysExTargetKind::global;
    return result;
  }
  if (projection.kind == Vsc32SysExProjectionKind::mixed) {
    result.kind = Vsc32SysExTargetKind::mixed;
    return result;
  }
  if (projection.kind == Vsc32SysExProjectionKind::unsupported) return result;
  const auto address = projection.address;
  const auto normalizedHigh = static_cast<std::uint8_t>(
      address.high == 0x50U || address.high == 0x51U
          ? address.high - 0x10U
          : address.high);
  if (projection.kind == Vsc32SysExProjectionKind::global) {
    result.kind = Vsc32SysExTargetKind::global;
  } else if (projection.kind == Vsc32SysExProjectionKind::part &&
             normalizedHigh == 0x40U &&
             ((address.middle >= 0x10U && address.middle <= 0x1fU) ||
              (address.middle >= 0x40U && address.middle <= 0x4fU))) {
    const auto block = static_cast<std::uint8_t>(address.middle & 0x0fU);
    result.kind = Vsc32SysExTargetKind::part;
    result.partChannel = block == 0U
        ? 9U
        : static_cast<std::uint8_t>(block <= 9U ? block - 1U : block);
  } else if (projection.kind == Vsc32SysExProjectionKind::drum &&
             normalizedHigh == 0x41U) {
    result.kind = Vsc32SysExTargetKind::drum;
    result.drumMap = static_cast<std::uint8_t>(address.middle >> 4U);
    result.drumNote = address.low;
  }
  return result;
}

// MIDI-1 channel messages have a fixed status-dependent payload shape. Keep a
// typed seven-family table as the authority so the validator and the manual
// coverage ledger cannot silently drift apart.
struct Vsc32Midi1MessageShape {
  std::uint8_t command{};
  std::uint8_t bytes{};
};

inline constexpr std::array<Vsc32Midi1MessageShape, 7U>
    vsc32Midi1MessageShapes{{
        {0x80U, 3U}, // note off
        {0x90U, 3U}, // note on
        {0xa0U, 3U}, // polyphonic key pressure
        {0xb0U, 3U}, // control change/channel mode
        {0xc0U, 2U}, // program change
        {0xd0U, 2U}, // channel pressure
        {0xe0U, 3U}, // pitch bend
    }};

static_assert(vsc32Midi1MessageShapes.size() == 7U);

struct Vsc32Midi1MessageContract {
  [[nodiscard]] static constexpr std::uint8_t bytesForCommand(
      const std::uint8_t command) noexcept {
    for (const auto& shape : vsc32Midi1MessageShapes)
      if (shape.command == command) return shape.bytes;
    return 0U;
  }

  [[nodiscard]] static constexpr bool valid(
      const std::span<const std::uint8_t> message) noexcept {
    if (message.size() < 2U || message.size() > 3U) return false;
    const auto status = message[0];
    if (status < 0x80U || status >= 0xf0U) return false;
    const auto command = static_cast<std::uint8_t>(status & 0xf0U);
    const auto expectedSize = bytesForCommand(command);
    if (expectedSize == 0U) return false;
    if (message.size() != expectedSize) return false;
    for (std::size_t index = 1U; index < message.size(); ++index)
      if (message[index] >= 0x80U) return false;
    return true;
  }
};

// Fixed-capacity segmentation for blocks containing reset SysEx. A reset is a
// state boundary, not an ordinary renderer event: MIDI before it must be
// submitted before the delegated instance is reset, while MIDI at/after the
// boundary must be submitted after reset. The planner owns only indices and
// sample ranges; event payloads remain in the caller's block.
struct Vsc32ResetBoundarySegment {
  std::uint32_t startFrame{};
  std::uint32_t endFrame{};
  std::uint16_t eventBegin{};
  std::uint16_t eventEnd{};
  bool resetAfter{};

  [[nodiscard]] constexpr bool valid(const std::size_t frameCount,
                                     const std::size_t eventCount) const noexcept {
    return startFrame <= endFrame && endFrame <= frameCount &&
           eventBegin <= eventEnd && eventEnd <= eventCount;
  }
};

class Vsc32ResetBoundaryPlanner final {
public:
  static constexpr std::size_t capacity =
      Vsc32EventSchedulerContract::shortQueueCapacity + 1U;

  [[nodiscard]] static bool isResetEvent(const RenderEvent& event) noexcept {
    if (event.type != EventType::sysex) return false;
    const auto projection = classifyVsc32SysEx(event.sysex);
    if (!projection.valid()) return false;
    if (projection.kind == Vsc32SysExProjectionKind::universalReset)
      return true;
    const auto address = projection.address;
    const auto normalizedHigh = static_cast<std::uint8_t>(
        address.high == 0x50U || address.high == 0x51U
            ? address.high - 0x10U
            : address.high);
    const auto decoded = gehenna::adel::decodeRolandGsDt1(event.sysex);
    return projection.kind == Vsc32SysExProjectionKind::global &&
           normalizedHigh == 0x40U && address.middle == 0x00U &&
           address.low == 0x7fU && decoded.ok() &&
           !decoded.message.data.empty() && decoded.message.data[0] == 0U;
  }

  [[nodiscard]] static bool plan(
      const std::span<const RenderEvent> events,
      const std::size_t frameCount,
      const std::span<Vsc32ResetBoundarySegment> output,
      std::size_t& outputCount) noexcept {
    if (events.size() > Vsc32EventSchedulerContract::shortQueueCapacity ||
        output.size() < events.size() + 1U)
      return false;
    // Preflight the complete input before touching caller-owned segments. A
    // malformed or out-of-order tail must not expose a partially planned
    // reset schedule to the adapter.
    std::uint32_t previousOffset = 0U;
    bool first = true;
    std::size_t candidateCount = 1U; // always includes the trailing segment
    for (std::size_t index = 0U; index < events.size(); ++index) {
      const auto& event = events[index];
      if (event.sourcePort >= midiPortCount ||
          event.sampleOffset > frameCount ||
          (!first && event.sampleOffset < previousOffset))
        return false;
      if (event.type == EventType::midi1) {
        if (event.midiSize > event.midi.size() ||
            !Vsc32Midi1MessageContract::valid(
                std::span<const std::uint8_t>{event.midi}.first(
                    event.midiSize)))
          return false;
      } else if (event.type == EventType::sysex) {
        if (event.sysex.empty() ||
            event.sysex.size() > Vsc32EventSchedulerContract::longMessageBytes ||
            !classifyVsc32SysEx(event.sysex).valid())
          return false;
      } else {
        return false;
      }
      if (isResetEvent(event)) ++candidateCount;
      previousOffset = event.sampleOffset;
      first = false;
    }
    if (candidateCount > output.size()) return false;

    // Validate all derived segments in a read-only pass. The source bounds
    // and ordering above make the commit pass below infallible.
    std::uint32_t startFrame = 0U;
    std::size_t eventBegin = 0U;
    std::size_t segmentIndex = 0U;
    for (std::size_t index = 0U; index < events.size(); ++index) {
      if (!isResetEvent(events[index])) continue;
      const Vsc32ResetBoundarySegment candidate{
          startFrame, events[index].sampleOffset,
          static_cast<std::uint16_t>(eventBegin),
          static_cast<std::uint16_t>(index), true};
      if (!candidate.valid(frameCount, events.size())) return false;
      ++segmentIndex;
      startFrame = events[index].sampleOffset;
      eventBegin = index + 1U;
    }
    const Vsc32ResetBoundarySegment trailing{
        startFrame, static_cast<std::uint32_t>(frameCount),
        static_cast<std::uint16_t>(eventBegin),
        static_cast<std::uint16_t>(events.size()), false};
    if (!trailing.valid(frameCount, events.size()) ||
        segmentIndex + 1U != candidateCount)
      return false;

    // Commit only after all validation succeeds; outputCount is likewise
    // unchanged on every rejected input path.
    startFrame = 0U;
    eventBegin = 0U;
    segmentIndex = 0U;
    for (std::size_t index = 0U; index < events.size(); ++index) {
      if (!isResetEvent(events[index])) continue;
      output[segmentIndex++] = {
          startFrame, events[index].sampleOffset,
          static_cast<std::uint16_t>(eventBegin),
          static_cast<std::uint16_t>(index), true};
      startFrame = events[index].sampleOffset;
      eventBegin = index + 1U;
    }
    output[segmentIndex++] = {
        startFrame, static_cast<std::uint32_t>(frameCount),
        static_cast<std::uint16_t>(eventBegin),
        static_cast<std::uint16_t>(events.size()), false};
    outputCount = segmentIndex;
    return true;
  }
};

enum class Vsc32SoundSet : std::uint8_t {
  sc88Pro,
  sc88,
  sc55,
};

struct Vsc32SoundSetCountContract {
  Vsc32SoundSet set{Vsc32SoundSet::sc88Pro};
  std::uint16_t documentedSounds{};
  std::uint16_t catalogSounds{};
  std::uint8_t documentedDrumSets{};
  std::uint8_t catalogDrumSets{};
  bool catalogIsSelectableAuthority{true};

  [[nodiscard]] constexpr std::uint16_t soundDelta() const noexcept {
    return documentedSounds >= catalogSounds
        ? static_cast<std::uint16_t>(documentedSounds - catalogSounds)
        : 0U;
  }

  [[nodiscard]] constexpr bool valid() const noexcept {
    return documentedSounds > 0U && catalogSounds > 0U &&
           catalogSounds <= documentedSounds && documentedDrumSets > 0U &&
           catalogDrumSets == documentedDrumSets && catalogIsSelectableAuthority;
  }
};

struct Vsc32SoundSetCoverageContract {
  std::array<Vsc32SoundSetCountContract, 3> sets{
      Vsc32SoundSetCountContract{Vsc32SoundSet::sc88Pro, 902, 902, 26, 26, true},
      Vsc32SoundSetCountContract{Vsc32SoundSet::sc88, 546, 544, 15, 15, true},
      Vsc32SoundSetCountContract{Vsc32SoundSet::sc55, 354, 350, 10, 10, true}};

  [[nodiscard]] constexpr bool valid() const noexcept {
    for (const auto& set : sets)
      if (!set.valid()) return false;
    return sets[0].set == Vsc32SoundSet::sc88Pro &&
           sets[1].set == Vsc32SoundSet::sc88 &&
           sets[2].set == Vsc32SoundSet::sc55;
  }
};

// The product help/settings surface and the generated patch catalog count
// different things.  Keep that distinction typed: the former is a documented
// surface total, while the latter is the selectable-coordinate authority used
// by program resolution.  A delta is therefore a metadata discrepancy, not a
// claim that either count measures hardware waveform or behavioral parity.
struct Vsc32SoundSetCountSemanticsContract {
  bool documentedCountIsSurfaceTotal{true};
  bool catalogCountIsSelectableRows{true};
  bool catalogIsProgramResolutionAuthority{true};
  bool discrepanciesAreMetadataOnly{true};
  bool hardwareParityNotImplied{true};
  // The help gives product-surface totals but does not identify the omitted
  // entries behind the SC-88/SC-55 deltas; keep that identity claim external.
  bool documentedEntryIdentityExternal{true};
  // Order matches Vsc32SoundSet: SC-88Pro, SC-88, SC-55. These are the
  // internal variation-table mappings prepared by the owner WaveSets; they
  // include hidden coordinates that are not selectable catalog rows.
  std::array<std::uint16_t, 3> internalVariationCoordinates{932, 576, 384};
  bool hiddenVariationCoordinatesNotSelectable{true};

  [[nodiscard]] constexpr bool valid(
      const Vsc32SoundSetCoverageContract& coverage) const noexcept {
    if (!coverage.valid() || !documentedCountIsSurfaceTotal ||
        !catalogCountIsSelectableRows || !catalogIsProgramResolutionAuthority ||
        !discrepanciesAreMetadataOnly || !hardwareParityNotImplied ||
        !documentedEntryIdentityExternal ||
        !hiddenVariationCoordinatesNotSelectable)
      return false;
    for (std::size_t index = 0U; index < coverage.sets.size(); ++index) {
      const auto& set = coverage.sets[index];
      if (internalVariationCoordinates[index] <= set.catalogSounds)
        return false;
      if (set.soundDelta() != 0U && !discrepanciesAreMetadataOnly)
        return false;
    }
    return true;
  }
};

// Runtime selector for the mutually-exclusive owner sound sets. Selecting a
// different set is a configuration operation: GS protocol state is reset and
// the owner media/model replacement remains outside the realtime thread.
struct Vsc32SoundSetSelectionState {
  Vsc32SoundSet active{Vsc32SoundSet::sc88Pro};
  std::uint64_t resetGeneration{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return static_cast<std::uint8_t>(active) <=
           static_cast<std::uint8_t>(Vsc32SoundSet::sc55);
  }

  [[nodiscard]] bool select(const Vsc32SoundSet next,
                            GsDeviceState& state) noexcept {
    if (static_cast<std::uint8_t>(next) >
        static_cast<std::uint8_t>(Vsc32SoundSet::sc55))
      return false;
    if (next == active) return true;
    if (resetGeneration == std::numeric_limits<std::uint64_t>::max())
      return false;
    active = next;
    state.reset(MidiResetMode::gs);
    ++resetGeneration;
    return true;
  }
};

// Settings-window behavior recovered from the VSC 3.x help.  The preset
// buttons and memory policy are product configuration, not private DSP
// equations; keeping them typed prevents a host integration from silently
// claiming that multiple sound sets can be active at once or that switching
// a set preserves stale module state.
enum class Vsc32MemoryPolicy : std::uint8_t {
  secureAlways,
  secureWhenPlaying,
};

// The Performance page exposes three named presets.  The manual identifies
// the choices but does not publish their complete numeric payloads; keep the
// identities and selection semantics in ADEL while leaving those payloads as
// an off-realtime, externally supplied configuration artifact.
enum class Vsc32PerformancePresetId : std::uint8_t {
  highQuality,
  defaultPreset,
  lightLoad,
};

struct Vsc32PerformancePresetContract {
  static constexpr std::size_t presetCount = 3U;

  std::array<Vsc32PerformancePresetId, presetCount> ids{
      Vsc32PerformancePresetId::highQuality,
      Vsc32PerformancePresetId::defaultPreset,
      Vsc32PerformancePresetId::lightLoad};
  bool selectionExclusive{true};
  bool numericPayloadExternal{true};
  bool appliesOffRealtime{true};

  [[nodiscard]] constexpr bool contains(
      const Vsc32PerformancePresetId id) const noexcept {
    for (const auto candidate : ids)
      if (candidate == id) return true;
    return false;
  }

  [[nodiscard]] constexpr bool valid() const noexcept {
    return ids[0] == Vsc32PerformancePresetId::highQuality &&
           ids[1] == Vsc32PerformancePresetId::defaultPreset &&
           ids[2] == Vsc32PerformancePresetId::lightLoad &&
           selectionExclusive && numericPayloadExternal &&
           appliesOffRealtime;
  }
};

struct Vsc32PerformancePresetSelectionState {
  Vsc32PerformancePresetId active{Vsc32PerformancePresetId::defaultPreset};
  std::uint64_t selectionGeneration{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return static_cast<std::uint8_t>(active) <=
        static_cast<std::uint8_t>(Vsc32PerformancePresetId::lightLoad);
  }

  [[nodiscard]] bool select(
      const Vsc32PerformancePresetId next,
      const Vsc32PerformancePresetContract& contract = {}) noexcept {
    if (!contract.valid() || !contract.contains(next)) return false;
    if (next == active) return true;
    if (selectionGeneration == std::numeric_limits<std::uint64_t>::max())
      return false;
    active = next;
    ++selectionGeneration;
    return true;
  }
};

struct Vsc32SettingsSurfaceContract {
  static constexpr std::uint8_t presetCount = 3;
  static constexpr std::uint8_t selectableSoundSetCount = 3;

  bool presetsSelectable{true};
  bool soundSetSelectable{true};
  bool soundSetsMutuallyExclusive{true};
  bool switchingSoundSetResetsModule{true};
  bool effectFilterTogglesSelectable{true};
  Vsc32MemoryPolicy memoryPolicy{Vsc32MemoryPolicy::secureAlways};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return presetCount == 3 && selectableSoundSetCount == 3 &&
           presetsSelectable && soundSetSelectable &&
           soundSetsMutuallyExclusive && switchingSoundSetResetsModule &&
           effectFilterTogglesSelectable &&
           (memoryPolicy == Vsc32MemoryPolicy::secureAlways ||
            memoryPolicy == Vsc32MemoryPolicy::secureWhenPlaying);
  }
};

// Configuration selector geometry joined from the VSC config snapshot and
// status selectors.  Offsets are logical byte offsets within the published
// snapshot, not host pointers or ABI-dependent struct layouts.
struct Vsc32ConfigSnapshotContract {
  static constexpr std::uint16_t snapshotBytes = 0x1c;
  static constexpr std::uint16_t configuredPolyphonyOffset = 0x14;
  static constexpr std::uint16_t effectivePolyphonyOffset = 0x10;
  static constexpr std::uint16_t cpuLoadTargetOffset = 0x08;

  std::uint16_t configuredPolyphony{128};
  std::uint16_t effectivePolyphony{128};
  std::uint8_t cpuLoadLimitPercent{70};
  bool adaptiveLoadControl{true};
  bool bufferCodecImplemented{true};
  bool dirtyMaskBounded{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return snapshotBytes == 0x1c &&
           configuredPolyphonyOffset + sizeof(std::uint16_t) <= snapshotBytes &&
           effectivePolyphonyOffset + sizeof(std::uint16_t) <= snapshotBytes &&
           cpuLoadTargetOffset < snapshotBytes &&
           configuredPolyphonyOffset != effectivePolyphonyOffset &&
           configuredPolyphony >= 2 && configuredPolyphony <= 128 &&
           effectivePolyphony >= 2 && effectivePolyphony <= configuredPolyphony &&
           cpuLoadLimitPercent <= 100 && adaptiveLoadControl &&
           bufferCodecImplemented &&
           dirtyMaskBounded && allocationFree;
  }
};

static_assert(Vsc32ConfigSnapshotContract::configuredPolyphonyOffset +
                  sizeof(std::uint16_t) <=
              Vsc32ConfigSnapshotContract::snapshotBytes);
static_assert(Vsc32ConfigSnapshotContract::effectivePolyphonyOffset +
                  sizeof(std::uint16_t) <=
              Vsc32ConfigSnapshotContract::snapshotBytes);
static_assert(Vsc32ConfigSnapshotContract::cpuLoadTargetOffset <
              Vsc32ConfigSnapshotContract::snapshotBytes);

// Fixed-layout configuration buffer for the documented selector 0x11 view.
// Only the three recovered scalar offsets are written; all other bytes remain
// reserved and zero, avoiding accidental ABI or owner-UI assumptions.
class Vsc32ConfigSnapshotBuffer final {
public:
  static constexpr std::uint32_t configuredBit = 1U << 0U;
  static constexpr std::uint32_t effectiveBit = 1U << 1U;
  static constexpr std::uint32_t cpuLimitBit = 1U << 2U;
  static constexpr std::uint32_t validDirtyMask =
      configuredBit | effectiveBit | cpuLimitBit;

  Vsc32ConfigSnapshotBuffer() noexcept {
    (void)setConfiguredPolyphony(128U);
    (void)setEffectivePolyphony(128U);
    (void)setCpuLoadLimitPercent(70U);
    clearDirtyMask();
  }

  [[nodiscard]] bool setConfiguredPolyphony(
      const std::uint16_t value) noexcept {
    if (value < 2U || value > 128U || value < effectivePolyphony()) return false;
    writeU16(Vsc32ConfigSnapshotContract::configuredPolyphonyOffset, value);
    dirtyMask_ |= configuredBit;
    return true;
  }

  [[nodiscard]] bool setEffectivePolyphony(
      const std::uint16_t value) noexcept {
    if (value < 2U || value > configuredPolyphony()) return false;
    writeU16(Vsc32ConfigSnapshotContract::effectivePolyphonyOffset, value);
    dirtyMask_ |= effectiveBit;
    return true;
  }

  [[nodiscard]] bool setCpuLoadLimitPercent(
      const std::uint8_t value) noexcept {
    if (value > 100U) return false;
    bytes_[Vsc32ConfigSnapshotContract::cpuLoadTargetOffset] = value;
    dirtyMask_ |= cpuLimitBit;
    return true;
  }

  [[nodiscard]] std::uint16_t configuredPolyphony() const noexcept {
    return readU16(Vsc32ConfigSnapshotContract::configuredPolyphonyOffset);
  }

  [[nodiscard]] std::uint16_t effectivePolyphony() const noexcept {
    return readU16(Vsc32ConfigSnapshotContract::effectivePolyphonyOffset);
  }

  [[nodiscard]] std::uint8_t cpuLoadLimitPercent() const noexcept {
    return bytes_[Vsc32ConfigSnapshotContract::cpuLoadTargetOffset];
  }

  [[nodiscard]] std::uint32_t dirtyMask() const noexcept { return dirtyMask_; }
  void clearDirtyMask() noexcept { dirtyMask_ = 0U; }

  [[nodiscard]] bool valid() const noexcept {
    return configuredPolyphony() >= 2U && configuredPolyphony() <= 128U &&
           effectivePolyphony() >= 2U &&
           effectivePolyphony() <= configuredPolyphony() &&
           cpuLoadLimitPercent() <= 100U &&
           (dirtyMask_ & ~validDirtyMask) == 0U;
  }

  [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept {
    return bytes_;
  }

private:
  void writeU16(const std::size_t offset, const std::uint16_t value) noexcept {
    bytes_[offset] = static_cast<std::uint8_t>(value & 0xffU);
    bytes_[offset + 1U] = static_cast<std::uint8_t>(value >> 8U);
  }

  [[nodiscard]] std::uint16_t readU16(const std::size_t offset) const noexcept {
    return static_cast<std::uint16_t>(bytes_[offset]) |
           static_cast<std::uint16_t>(bytes_[offset + 1U] << 8U);
  }

  std::array<std::uint8_t, Vsc32ConfigSnapshotContract::snapshotBytes> bytes_{};
  std::uint32_t dirtyMask_{};
};

// Pitch laws are represented as unit/normalization contracts.  The actual
// wave/tone tables remain external evidence and are not copied across ADEL.
struct Vsc32PitchLawContract {
  bool descriptorRootKeyInMidiKeys{true};
  bool descriptorInitialTuningInTenthsCent{true};
  bool partialCoarseInSemitones{true};
  bool partialFineInCents{true};
  bool keyFollowUsesTenthsRatio{true};
  bool scaleTuningAddsCents{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return descriptorRootKeyInMidiKeys && descriptorInitialTuningInTenthsCent &&
           partialCoarseInSemitones && partialFineInCents &&
           keyFollowUsesTenthsRatio && scaleTuningAddsCents;
  }
};

// The recovered VSC pitch producer is an additive cents-domain join.  Static
// key/tone terms, part/global offsets, envelope and portamento contributions,
// and the LFO output are summed before the owner's clamped cents-to-ratio
// conversion.  The owner tables remain prepared-model inputs; this contract
// only exposes the proven arithmetic boundary to an ADEL renderer.
struct Vsc32PitchJoinContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool additiveCentsDomain{true};
  bool pitchBendUsesSensitivity{true};
  bool lfoOutputMultipliesDepth{true};
  bool ratioClampMinus9600Plus9600{true};
  bool ratioUsesTwelveHundredCentsPerOctave{true};
  bool ownerTableIndexPerTenthCent{true};
  bool ownerTableOctavePeriod12000{true};
  bool ownerRoundBiasHalf{true};
  bool allocationFree{true};
  bool ownerCurveTablesExternal{true};
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity &&
           additiveCentsDomain && pitchBendUsesSensitivity &&
           lfoOutputMultipliesDepth && ratioClampMinus9600Plus9600 &&
           ratioUsesTwelveHundredCentsPerOctave &&
           ownerTableIndexPerTenthCent && ownerTableOctavePeriod12000 &&
           ownerRoundBiasHalf && allocationFree && ownerCurveTablesExternal &&
           fixedCapacity && capacityBound && transactionalSync;
  }
};

// The owner converter consumes two fractional lookup planes (low/high byte)
// and signed octave factors after the tenth-cent quantization above.  Keep the
// tables caller-owned and bounded so an exact owner payload can be attached
// later without putting proprietary data or allocation on the render path.
struct Vsc32PitchTableJoinContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  static constexpr std::uint16_t fractionalPeriod = 12000U;
  static constexpr std::uint8_t fractionalHighCount = 47U;
  static constexpr std::uint8_t maximumOctaves = 8U;

  bool lowBytePlaneRequired{true};
  bool highBytePlaneRequired{true};
  bool signedOctaveFactorsRequired{true};
  bool allocationFree{true};
  bool ownerTablesExternal{true};
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity &&
           fractionalPeriod == 12000U && fractionalHighCount == 47U &&
           maximumOctaves == 8U && lowBytePlaneRequired &&
           highBytePlaneRequired && signedOctaveFactorsRequired &&
           allocationFree && ownerTablesExternal && fixedCapacity &&
           capacityBound && transactionalSync;
  }
};

enum class Vsc32NrpnValueMode : std::uint8_t {
  relativeCentered,
  absolute,
};

struct Vsc32NrpnParameterContract {
  std::uint8_t msb{};
  // 0xff denotes the documented drum-note wildcard (rr).
  std::uint8_t lsb{};
  Vsc32NrpnValueMode valueMode{Vsc32NrpnValueMode::relativeCentered};
  bool drumScoped{};
  std::uint8_t targetIndex{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const bool lsbValid = lsb < 128 || lsb == 0xff;
    const bool targetValid = drumScoped ? lsb == 0xff : targetIndex < 8;
    return msb < 128 && lsbValid && targetValid;
  }
};

// Complete VSC 3.x NRPN table from the implementation manual: seven tone
// relative controls and six drum-note absolute/relative controls.  Keeping
// this table typed prevents a future reducer from silently dropping one lane.
inline constexpr std::array<Vsc32NrpnParameterContract, 13>
    vsc32DocumentedNrpnParameters{{
        {0x01, 0x08, Vsc32NrpnValueMode::relativeCentered, false, 0},
        {0x01, 0x09, Vsc32NrpnValueMode::relativeCentered, false, 1},
        {0x01, 0x0a, Vsc32NrpnValueMode::relativeCentered, false, 7},
        {0x01, 0x20, Vsc32NrpnValueMode::relativeCentered, false, 2},
        {0x01, 0x63, Vsc32NrpnValueMode::relativeCentered, false, 4},
        {0x01, 0x64, Vsc32NrpnValueMode::relativeCentered, false, 5},
        {0x01, 0x66, Vsc32NrpnValueMode::relativeCentered, false, 6},
        {0x18, 0xff, Vsc32NrpnValueMode::relativeCentered, true, 0},
        {0x1a, 0xff, Vsc32NrpnValueMode::absolute, true, 0},
        {0x1c, 0xff, Vsc32NrpnValueMode::absolute, true, 0},
        {0x1d, 0xff, Vsc32NrpnValueMode::absolute, true, 0},
        {0x1e, 0xff, Vsc32NrpnValueMode::absolute, true, 0},
        {0x1f, 0xff, Vsc32NrpnValueMode::absolute, true, 0},
    }};

struct Vsc32NrpnContract {
  bool receiveGate{true};
  bool dataEntryMsbAccepted{true};
  bool dataEntryLsbIgnored{true};
  bool resetOnGmSystemOn{true};
  bool preserveOnProgramChange{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (!receiveGate || !dataEntryMsbAccepted || !dataEntryLsbIgnored ||
        !resetOnGmSystemOn || !preserveOnProgramChange)
      return false;
    for (const auto& parameter : vsc32DocumentedNrpnParameters)
      if (!parameter.valid()) return false;
    return true;
  }
};

struct Vsc32EffectLawContract {
  std::uint8_t maximumReverbMacro{7};
  std::uint8_t maximumChorusControl{127};
  std::uint8_t maximumDelayControl{127};
  bool sendsNormalizedBy127{true};
  bool delayTapsScaleWithSampleRate{true};
  bool chorusTapsScaleWithSampleRate{true};
  bool separateStereoDryBuses{true};
  bool reverbAndDelayCanChain{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return maximumReverbMacro <= 7 && maximumChorusControl == 127 &&
           maximumDelayControl == 127 && sendsNormalizedBy127 &&
           delayTapsScaleWithSampleRate && chorusTapsScaleWithSampleRate &&
           separateStereoDryBuses && reverbAndDelayCanChain;
  }
};

enum class Vsc32EffectUpdatePhase : std::uint8_t {
  idle = 0,
  clear = 1,
  rebuild = 2,
  active = 3,
};

struct Vsc32EffectTransitionContract {
  bool parameterChangeClearsRing{true};
  bool cursorPreservedAcrossClear{true};
  bool reverbResetsFilterAndDelay{true};
  bool boundedFourStateProtocol{true};
  bool allocationFree{true};
  bool cacheObservesParameterChanges{true};
  bool frameProjection{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return parameterChangeClearsRing && cursorPreservedAcrossClear &&
           reverbResetsFilterAndDelay && boundedFourStateProtocol &&
           allocationFree && cacheObservesParameterChanges &&
           frameProjection && recurrenceExternal;
  }
};

// Compact value-only snapshot of the effect update protocol. It makes the
// clear/rebuild boundary observable to a renderer without exporting ring
// buffers or any private recurrence state.
struct Vsc32EffectTransitionFrame {
  Vsc32EffectUpdatePhase phase{Vsc32EffectUpdatePhase::idle};
  std::uint32_t cursor{};
  std::uint32_t generation{};
  bool parameterChangePending{};
  bool ringClearRequired{};
  bool filterDelayResetRequired{};
  bool cursorPreserved{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return static_cast<std::uint8_t>(phase) <=
               static_cast<std::uint8_t>(Vsc32EffectUpdatePhase::active) &&
           generation != 0U && cursorPreserved &&
           parameterChangePending ==
               (phase == Vsc32EffectUpdatePhase::clear ||
                phase == Vsc32EffectUpdatePhase::rebuild) &&
           ringClearRequired == (phase == Vsc32EffectUpdatePhase::clear) &&
           filterDelayResetRequired ==
               (phase == Vsc32EffectUpdatePhase::clear);
  }
};

// Value-only effect update protocol recovered from the three native dispatch
// paths. A parameter change clears the ring while preserving its cursor, then
// rebuilds before returning to the active phase; the actual recurrence buffers
// remain owned by the prepared/runtime effect implementation.
class Vsc32EffectTransitionState final {
public:
  void reset(const std::uint32_t cursor = 0U) noexcept {
    phase_ = Vsc32EffectUpdatePhase::idle;
    cursor_ = cursor;
    ++generation_;
    if (generation_ == 0U) generation_ = 1U;
  }

  void requestParameterChange() noexcept {
    phase_ = Vsc32EffectUpdatePhase::clear;
    ++generation_;
    if (generation_ == 0U) generation_ = 1U;
  }

  [[nodiscard]] bool advance() noexcept {
    switch (phase_) {
      case Vsc32EffectUpdatePhase::idle:
        phase_ = Vsc32EffectUpdatePhase::active;
        break;
      case Vsc32EffectUpdatePhase::clear:
        phase_ = Vsc32EffectUpdatePhase::rebuild;
        break;
      case Vsc32EffectUpdatePhase::rebuild:
        phase_ = Vsc32EffectUpdatePhase::active;
        break;
      case Vsc32EffectUpdatePhase::active:
        break;
    }
    return true;
  }

  [[nodiscard]] Vsc32EffectUpdatePhase phase() const noexcept { return phase_; }
  [[nodiscard]] std::uint32_t cursor() const noexcept { return cursor_; }
  [[nodiscard]] std::uint32_t generation() const noexcept { return generation_; }

  [[nodiscard]] Vsc32EffectTransitionFrame frame() const noexcept {
    const auto clearing = phase_ == Vsc32EffectUpdatePhase::clear;
    const auto pending = clearing || phase_ == Vsc32EffectUpdatePhase::rebuild;
    return {phase_, cursor_, generation_, pending, clearing, clearing, true};
  }

  // Bind the clear phase to the rate-sized ring operation without exposing
  // owner buffers. A clear frame is available only during the explicit clear
  // phase and preserves the cursor captured by the transition state.
  [[nodiscard]] Vsc32DelayRingClearFrame delayRingClearFrame(
      const std::uint32_t blockFrames) const noexcept;

  void setCursor(const std::uint32_t cursor) noexcept { cursor_ = cursor; }

private:
  Vsc32EffectUpdatePhase phase_{Vsc32EffectUpdatePhase::idle};
  std::uint32_t cursor_{};
  std::uint32_t generation_{};
};

// Voice memory topology is distinct from lifecycle state: the legacy engine
// has fixed allocator records and larger render objects, plus three ranked
// per-part lists and a two-partial continuity link.
struct Vsc32VoiceTopologyContract {
  static constexpr std::uint16_t allocatorRecordCount = 128;
  static constexpr std::uint16_t allocatorRecordBytes = 0x44;
  static constexpr std::uint16_t runtimeObjectBytes = 0x114;

  bool releaseTailVictimClass{true};
  bool sustainedHoldVictimClass{true};
  bool keyDownVictimClass{true};
  bool linkedPartialPair{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return allocatorRecordCount == 128 && allocatorRecordBytes == 0x44 &&
           runtimeObjectBytes == 0x114 && releaseTailVictimClass &&
           sustainedHoldVictimClass && keyDownVictimClass && linkedPartialPair;
  }
};

struct Vsc32StatePublicationContract {
  std::uint16_t schemaVersion{1};
  static constexpr std::uint8_t publicationSlotCount = 3U;
  static constexpr std::uint8_t sequenceSlotMask = 0x03U;
  static constexpr std::uint8_t sequenceGenerationShift = 2U;
  bool pointerFree{true};
  bool producerOffAudioThread{true};
  bool immutablePublication{true};
  bool consumerReadOnly{true};
  bool noOwnerHandles{true};
  bool publicationBufferImplemented{true};
  bool sequenceSlotEncodingBounded{true};
  bool sequenceCodecHelpersBounded{true};
  bool generationOverflowRejected{true};
  bool consumerRetryBounded{true};

  [[nodiscard]] static constexpr std::uint64_t encodeSequence(
      const std::uint64_t generation, const std::size_t slot) noexcept {
    if (slot >= publicationSlotCount ||
        generation > (std::numeric_limits<std::uint64_t>::max() >>
                      sequenceGenerationShift))
      return 0U;
    return (generation << sequenceGenerationShift) |
        static_cast<std::uint64_t>(slot);
  }

  [[nodiscard]] static constexpr std::uint64_t maximumGeneration() noexcept {
    return std::numeric_limits<std::uint64_t>::max() >>
        sequenceGenerationShift;
  }

  [[nodiscard]] static constexpr bool generationCanAdvance(
      const std::uint64_t generation) noexcept {
    return generation < maximumGeneration();
  }

  [[nodiscard]] static constexpr std::size_t decodeSlot(
      const std::uint64_t sequence) noexcept {
    return static_cast<std::size_t>(sequence & sequenceSlotMask);
  }

  [[nodiscard]] static constexpr std::uint64_t decodeGeneration(
      const std::uint64_t sequence) noexcept {
    return sequence >> sequenceGenerationShift;
  }

  [[nodiscard]] constexpr bool valid() const noexcept {
    return schemaVersion == 1 && pointerFree && producerOffAudioThread &&
           immutablePublication && consumerReadOnly && noOwnerHandles &&
           publicationBufferImplemented &&
           publicationSlotCount <= sequenceSlotMask &&
           sequenceGenerationShift > 0U &&
           sequenceGenerationShift < 64U &&
           sequenceSlotMask < (std::uint8_t{1U} << sequenceGenerationShift) &&
           sequenceSlotEncodingBounded && sequenceCodecHelpersBounded &&
           generationOverflowRejected && consumerRetryBounded;
  }
};

// Forward declaration for the constexpr public-shape ledger check. The
// definition follows the selector table below; keeping this hook here makes
// `Vsc32DeviceProtocolContract::valid()` depend on the actual table rather
// than a free-standing flag.
[[nodiscard]] constexpr bool vsc32PublicIoctlShapeTableCanonical() noexcept;

// The public Win32 DeviceIoControl selector table and the private VxD
// register/protocol paths are separate evidence domains.  ADEL exposes the
// boundary without promoting one wire format into the other.
struct Vsc32DeviceProtocolContract {
  bool publicWin32DeviceIoControlBoundary{true};
  bool privateVxdProtocolOpaque{true};
  bool noCrossProtocolPromotion{true};
  bool publicSelectorShapesTyped{true};
  bool publicSelectorShapesExhaustive{true};
  bool selectorShapeTableBound{true};
  bool selectorBufferBoundsChecked{true};
  bool privateSelectorNamespaceOpaque{true};
  bool allocationFreeProjection{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return publicWin32DeviceIoControlBoundary && privateVxdProtocolOpaque &&
           noCrossProtocolPromotion && publicSelectorShapesTyped &&
           publicSelectorShapesExhaustive && selectorShapeTableBound &&
           selectorBufferBoundsChecked && privateSelectorNamespaceOpaque &&
           allocationFreeProjection && vsc32PublicIoctlShapeTableCanonical();
  }
};

// Public DeviceIoControl selectors recovered from the VSC API shim.  These
// names describe the caller-visible operation only; the private VxD register
// protocol remains intentionally opaque and is not represented by this enum.
enum class Vsc32PublicIoctlSelector : std::uint8_t {
  synthStatus = 0x06,
  level = 0x07,
  partInfo = 0x08,
  setPartActive = 0x09,
  previousNoteOnOff = 0x0a,
  masterCoarseTune = 0x0b,
  registerChangeEvent = 0x0d,
  unregisterChangeEvent = 0x0e,
  receiveProjection = 0x11,
  toneNames = 0x12,
  rhythmSetNames = 0x13,
  partInfo2 = 0x14,
  setPartInfo2 = 0x15,
  systemGm2 = 0x16,
  changedPartParameter = 0x17,
  setMasterVolumeMidi = 0x18,
  setMasterPanMidi = 0x19,
};

struct Vsc32PublicIoctlFrame {
  Vsc32PublicIoctlSelector selector{Vsc32PublicIoctlSelector::synthStatus};
  std::uint16_t inputBytes{};
  std::uint16_t outputBytes{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    switch (selector) {
      case Vsc32PublicIoctlSelector::synthStatus:
        return inputBytes == 0U && outputBytes == 12U;
      case Vsc32PublicIoctlSelector::level:
        return inputBytes == 0U && outputBytes == 64U;
      case Vsc32PublicIoctlSelector::partInfo:
        return inputBytes == 0U && outputBytes == 320U;
      case Vsc32PublicIoctlSelector::setPartActive:
        return inputBytes == 0U && outputBytes == 16U;
      case Vsc32PublicIoctlSelector::previousNoteOnOff:
        return inputBytes == 0U && outputBytes == 4U;
      case Vsc32PublicIoctlSelector::masterCoarseTune:
        return inputBytes == 2U && outputBytes == 0U;
      case Vsc32PublicIoctlSelector::registerChangeEvent:
        return inputBytes == 4U && outputBytes == 0U;
      case Vsc32PublicIoctlSelector::unregisterChangeEvent:
        return inputBytes == 0U && outputBytes == 0U;
      case Vsc32PublicIoctlSelector::receiveProjection:
        return inputBytes == 116U && outputBytes == 0U;
      case Vsc32PublicIoctlSelector::toneNames:
        return inputBytes == 4U && outputBytes == 512U;
      case Vsc32PublicIoctlSelector::rhythmSetNames:
        return inputBytes == 0U && outputBytes == 512U;
      case Vsc32PublicIoctlSelector::partInfo2:
      case Vsc32PublicIoctlSelector::setPartInfo2:
        return inputBytes == 4U && outputBytes == 32U;
      case Vsc32PublicIoctlSelector::systemGm2:
        return inputBytes == 0U && outputBytes == 4U;
      case Vsc32PublicIoctlSelector::changedPartParameter:
        return inputBytes == 0U && outputBytes == 492U;
      case Vsc32PublicIoctlSelector::setMasterVolumeMidi:
        return inputBytes == 1U && outputBytes == 0U;
      case Vsc32PublicIoctlSelector::setMasterPanMidi:
        return inputBytes == 0U && outputBytes == 1U;
    }
    return false;
  }
};

// Complete caller-visible selector geometry recovered from the VSC API shim.
// Keeping this table beside the validator makes the documented surface
// enumerable for tests and host adapters without exposing the private VxD
// payload format.
inline constexpr std::array<Vsc32PublicIoctlFrame, 17U>
    vsc32PublicIoctlShapes{{
        {Vsc32PublicIoctlSelector::synthStatus, 0U, 12U},
        {Vsc32PublicIoctlSelector::level, 0U, 64U},
        {Vsc32PublicIoctlSelector::partInfo, 0U, 320U},
        {Vsc32PublicIoctlSelector::setPartActive, 0U, 16U},
        {Vsc32PublicIoctlSelector::previousNoteOnOff, 0U, 4U},
        {Vsc32PublicIoctlSelector::masterCoarseTune, 2U, 0U},
        {Vsc32PublicIoctlSelector::registerChangeEvent, 4U, 0U},
        {Vsc32PublicIoctlSelector::unregisterChangeEvent, 0U, 0U},
        {Vsc32PublicIoctlSelector::receiveProjection, 116U, 0U},
        {Vsc32PublicIoctlSelector::toneNames, 4U, 512U},
        {Vsc32PublicIoctlSelector::rhythmSetNames, 0U, 512U},
        {Vsc32PublicIoctlSelector::partInfo2, 4U, 32U},
        {Vsc32PublicIoctlSelector::setPartInfo2, 4U, 32U},
        {Vsc32PublicIoctlSelector::systemGm2, 0U, 4U},
        {Vsc32PublicIoctlSelector::changedPartParameter, 0U, 492U},
        {Vsc32PublicIoctlSelector::setMasterVolumeMidi, 1U, 0U},
        {Vsc32PublicIoctlSelector::setMasterPanMidi, 0U, 1U},
    }};

[[nodiscard]] constexpr bool vsc32PublicIoctlShapeTableCanonical() noexcept {
  if (vsc32PublicIoctlShapes.size() != 17U) return false;
  for (std::size_t index = 0U; index < vsc32PublicIoctlShapes.size(); ++index) {
    if (!vsc32PublicIoctlShapes[index].valid()) return false;
    for (std::size_t other = index + 1U;
         other < vsc32PublicIoctlShapes.size(); ++other)
      if (vsc32PublicIoctlShapes[index].selector ==
          vsc32PublicIoctlShapes[other].selector)
        return false;
  }
  return true;
}

static_assert(vsc32PublicIoctlShapeTableCanonical());

// Buffer-only validator for the public Win32 selector boundary.  It checks
// the recovered byte geometry without parsing or exposing the private VxD
// payload; callers can use it before dispatching an application-side request.
class Vsc32PublicIoctlBufferValidator final {
public:
  [[nodiscard]] static bool validate(
      const Vsc32PublicIoctlSelector selector,
      const std::span<const std::uint8_t> input,
      const std::span<const std::uint8_t> output) noexcept {
    if (input.size() > 0xffffU || output.size() > 0xffffU)
      return false;
    const Vsc32PublicIoctlFrame frame{
        selector, static_cast<std::uint16_t>(input.size()),
        static_cast<std::uint16_t>(output.size())};
    return frame.valid();
  }
};

struct Vsc32PcmPlaybackContract {
  bool signedEightBitAbsolutePcm{true};
  bool oneSamplePerPayloadByte{true};
  bool loopEndExclusive{true};
  bool forwardCursorWrap{true};
  bool noDeltaAccumulation{true};
  bool signedByteDecodeBounded{true};
  bool normalizationExplicit{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return signedEightBitAbsolutePcm && oneSamplePerPayloadByte &&
           loopEndExclusive && forwardCursorWrap && noDeltaAccumulation &&
           signedByteDecodeBounded && normalizationExplicit && allocationFree;
  }
};

// VSC.vxd consumes one absolute signed byte per PCM point.  Keep conversion
// and normalization in one allocation-free helper so preparation and later
// probes cannot silently diverge on the 0x80..0xff byte range.
class Vsc32PcmPlaybackReader final {
public:
  [[nodiscard]] static bool readSigned8(
      const std::span<const std::byte> pcm, const std::size_t index,
      std::int8_t& sample) noexcept {
    if (index >= pcm.size()) return false;
    sample = static_cast<std::int8_t>(std::to_integer<std::uint8_t>(pcm[index]));
    return true;
  }

  [[nodiscard]] static bool readNormalized(
      const std::span<const std::byte> pcm, const std::size_t index,
      float& sample) noexcept {
    std::int8_t signedSample{};
    if (!readSigned8(pcm, index, signedSample)) return false;
    sample = static_cast<float>(signedSample) / 128.0F;
    return std::isfinite(sample) && sample >= -1.0F && sample <= 1.0F;
  }
};

struct Vsc32OutputQuantizationContract {
  std::uint8_t bits{16};
  bool interleavedStereo{true};
  bool signedInteger{true};
  bool clampsToSignedRange{true};
  bool roundsBeforeStore{true};
  bool masterRamp{true};
  bool interleaveSizeBounded{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return bits == 16 && interleavedStereo && signedInteger &&
           clampsToSignedRange && roundsBeforeStore && masterRamp &&
           interleaveSizeBounded;
  }
};

// Host-independent signed-16 output conversion for the ADEL sink boundary.
// The renderer remains float32 internally; callers that need the documented
// interleaved integer form can use this fixed-width, allocation-free writer.
class Vsc32OutputQuantizer final {
public:
  [[nodiscard]] static std::int16_t quantize(const float sample) noexcept {
    if (!std::isfinite(sample)) return 0;
    if (sample <= -1.0F) return static_cast<std::int16_t>(-32768);
    if (sample >= 1.0F) return static_cast<std::int16_t>(32767);
    const auto rounded = static_cast<long>(
        std::round(sample * 32768.0F));
    if (rounded < -32768L) return static_cast<std::int16_t>(-32768);
    if (rounded > 32767L) return static_cast<std::int16_t>(32767);
    return static_cast<std::int16_t>(rounded);
  }

  [[nodiscard]] static bool interleave(
      const std::span<const float> left,
      const std::span<const float> right,
      const std::span<std::int16_t> output) noexcept {
    if (left.size() != right.size() ||
        left.size() > std::numeric_limits<std::size_t>::max() / 2U ||
        output.size() != left.size() * 2U)
      return false;
    for (std::size_t index = 0U; index < left.size(); ++index) {
      output[index * 2U] = quantize(left[index]);
      output[index * 2U + 1U] = quantize(right[index]);
    }
    return true;
  }
};

struct Vsc32StatePersistenceContract {
  static constexpr std::uint8_t selector = 0x11;
  static constexpr std::uint8_t namedProjectionCount = 15;

  bool inPlaceSelectorBuffer{true};
  bool dirtyMaskTracked{true};
  bool iniPersistenceOutsideRealtime{true};
  bool explicitSchemaVersion{true};
  bool resetDoesNotPerformIo{true};
  bool opaqueNamedValueSlots{true};
  bool namedValuesBounded{true};
  bool dirtyMaskBounded{true};
  bool allocationFree{true};
  bool immutablePublication{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return inPlaceSelectorBuffer && dirtyMaskTracked &&
           iniPersistenceOutsideRealtime && explicitSchemaVersion &&
           resetDoesNotPerformIo && opaqueNamedValueSlots &&
           namedValuesBounded && dirtyMaskBounded && allocationFree &&
           immutablePublication;
  }
};

// Fixed value-only bridge for the documented selector 11h persistence
// operation.  The legacy format names fifteen projections but does not give
// this layer their private meanings, so the slots remain opaque bytes.  The
// realtime side can stage and dirty-track them without performing INI/file
// I/O; an application boundary may later serialize the snapshot off-thread.
struct Vsc32StatePersistenceFrame {
  static constexpr std::uint16_t schemaVersion = 1U;
  static constexpr std::uint16_t validDirtyMask =
      static_cast<std::uint16_t>((1U <<
                                  Vsc32StatePersistenceContract::namedProjectionCount) -
                                 1U);

  std::uint16_t frameSchemaVersion{schemaVersion};
  std::uint8_t selector{Vsc32StatePersistenceContract::selector};
  std::uint16_t dirtyMask{};
  std::array<std::uint8_t,
             Vsc32StatePersistenceContract::namedProjectionCount>
      namedValues{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (frameSchemaVersion != schemaVersion ||
        selector != Vsc32StatePersistenceContract::selector ||
        (dirtyMask & static_cast<std::uint16_t>(~validDirtyMask)) != 0U)
      return false;
    for (const auto value : namedValues)
      if (value >= 128U) return false;
    return true;
  }

  [[nodiscard]] constexpr bool dirty(const std::size_t index) const noexcept {
    return index < namedValues.size() &&
           (dirtyMask & static_cast<std::uint16_t>(1U << index)) != 0U;
  }

  [[nodiscard]] constexpr std::uint8_t value(
      const std::size_t index) const noexcept {
    return index < namedValues.size() ? namedValues[index] : 0U;
  }

  [[nodiscard]] constexpr bool setValue(
      const std::size_t index, const std::uint8_t value) noexcept {
    if (!valid() || index >= namedValues.size() || value >= 128U) return false;
    if (namedValues[index] == value) return true;
    namedValues[index] = value;
    dirtyMask |= static_cast<std::uint16_t>(1U << index);
    return true;
  }

  constexpr void clearDirty() noexcept { dirtyMask = 0U; }

  constexpr void reset() noexcept {
    frameSchemaVersion = schemaVersion;
    selector = Vsc32StatePersistenceContract::selector;
    dirtyMask = 0U;
    namedValues.fill(0U);
  }
};

// Selector-11h persistence is published independently from the much larger
// GS state snapshot.  Keeping a small sequence-checked bridge avoids enlarging
// the stack-sensitive Vsc32StateSnapshot while retaining immutable,
// allocation-free handoff semantics for the opaque named values.
class Vsc32StatePersistencePublisher final {
public:
  static constexpr std::size_t slotCount =
      Vsc32StatePublicationContract::publicationSlotCount;

  Vsc32StatePersistencePublisher() noexcept {
    const Vsc32StatePersistenceFrame initial{};
    writeSlot(0U, initial);
  }

  [[nodiscard]] bool publish(
      const Vsc32StatePersistenceFrame& frame) noexcept {
    if (!frame.valid()) return false;
    const auto current = sequence_.load(std::memory_order_acquire);
    const auto currentSlot = Vsc32StatePublicationContract::decodeSlot(current);
    const auto nextSlot = (currentSlot + 1U) % slotCount;
    const auto currentGeneration =
        Vsc32StatePublicationContract::decodeGeneration(current);
    if (!Vsc32StatePublicationContract::generationCanAdvance(
            currentGeneration))
      return false;
    const auto generation = currentGeneration + 1U;
    const auto encoded = Vsc32StatePublicationContract::encodeSequence(
        generation, nextSlot);
    if (encoded == 0U) return false;
    writeSlot(nextSlot, frame);
    sequence_.store(encoded, std::memory_order_release);
    return true;
  }

  [[nodiscard]] bool read(Vsc32StatePersistenceFrame& frame) const noexcept {
    for (std::size_t attempt = 0U;
         attempt < Vsc32StatePublicationContract::publicationSlotCount * 2U;
         ++attempt) {
      const auto before = sequence_.load(std::memory_order_acquire);
      const auto slot = Vsc32StatePublicationContract::decodeSlot(before);
      if (slot >= slotCount) continue;
      readSlot(slot, frame);
      const auto after = sequence_.load(std::memory_order_acquire);
      if (before == after) return frame.valid();
    }
    return false;
  }

  [[nodiscard]] std::uint64_t generation() const noexcept {
    return Vsc32StatePublicationContract::decodeGeneration(
        sequence_.load(std::memory_order_acquire));
  }

private:
  struct AtomicSlot {
    std::array<std::atomic<std::uint8_t>, sizeof(Vsc32StatePersistenceFrame)>
        bytes{};
  };

  void writeSlot(const std::size_t slot,
                 const Vsc32StatePersistenceFrame& frame) noexcept {
    std::array<std::uint8_t, sizeof(Vsc32StatePersistenceFrame)> bytes{};
    std::memcpy(bytes.data(), &frame, sizeof(frame));
    for (std::size_t index = 0U; index < bytes.size(); ++index)
      slots_[slot].bytes[index].store(bytes[index], std::memory_order_relaxed);
  }

  void readSlot(const std::size_t slot,
                Vsc32StatePersistenceFrame& frame) const noexcept {
    std::array<std::uint8_t, sizeof(Vsc32StatePersistenceFrame)> bytes{};
    for (std::size_t index = 0U; index < bytes.size(); ++index)
      bytes[index] = slots_[slot].bytes[index].load(std::memory_order_relaxed);
    std::memcpy(&frame, bytes.data(), sizeof(frame));
  }

  std::array<AtomicSlot, slotCount> slots_{};
  std::atomic<std::uint64_t> sequence_{};
};

static_assert(std::is_trivially_copyable_v<Vsc32StatePersistenceFrame>);
static_assert(std::is_standard_layout_v<Vsc32StatePersistenceFrame>);

// Product/UI and Windows multimedia surfaces remain integration boundaries;
// they are named here so they cannot be mistaken for native voice-DSP claims.
struct Vsc32ApplicationBoundaryContract {
  bool playerTransportOutsideCore{true};
  bool offlineRenderOutsideRealtime{true};
  bool visualizationOutsideCore{true};
  bool registrationOutsideCore{true};
  bool windowsMidiDriverOutsideCore{true};
  bool hostAudioDeviceOutsideCore{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return playerTransportOutsideCore && offlineRenderOutsideRealtime &&
           visualizationOutsideCore && registrationOutsideCore &&
           windowsMidiDriverOutsideCore && hostAudioDeviceOutsideCore;
  }
};

// Owner WaveSet media is an external preparation input, never a runtime
// dependency. This contract makes the clean-room boundary explicit: the
// realtime instance consumes only its immutable prepared model and does not
// load/call a Roland DLL or touch the filesystem.
struct Vsc32RuntimeDependencyContract {
  bool ownerMediaExternal{true};
  bool preparedModelOwnsDecodedData{true};
  bool noOwnerDllRuntimeDependency{true};
  bool noDynamicLoadingOnRealtimePath{true};
  bool noFilesystemOnRealtimePath{true};
  bool noOwnerCallbacksOnRealtimePath{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return ownerMediaExternal && preparedModelOwnsDecodedData &&
           noOwnerDllRuntimeDependency && noDynamicLoadingOnRealtimePath &&
           noFilesystemOnRealtimePath && noOwnerCallbacksOnRealtimePath;
  }
};

// Prepared-model receipt for the VSC WaveSet conversion boundary.  The
// counts are deliberately metadata-only: they attest that preparation bound
// the complete profile/fingerprint set and non-empty immutable tables, but do
// not expose owner media or claim that every catalog row has been audibly
// matched.
struct Vsc32PreparedModelContract {
  static constexpr std::uint16_t schemaVersion = 1U;
  static constexpr std::uint8_t allProfilesMask = 0x07U;

  std::uint16_t contractSchemaVersion{schemaVersion};
  std::uint16_t profileCount{3U};
  std::uint16_t fingerprintCount{3U};
  std::uint8_t profileCoverageMask{allProfilesMask};
  std::array<std::uint8_t, 3U> profileIdentityOrder{0U, 1U, 2U};
  std::uint32_t waveformCount{1U};
  std::uint32_t descriptorCount{1U};
  std::uint32_t catalogEntryCount{1U};
  bool completeProfileSet{true};
  bool immutablePublication{true};
  bool decodedWaveformsOwned{true};
  bool pointerFreeMetadata{true};
  bool exactGeometryValidated{true};
  bool deterministicOrdering{true};
  bool catalogIdentityBound{true};
  bool preparationOffRealtime{true};
  bool ownerMediaExternal{true};
  bool profileIdentityBound{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return contractSchemaVersion == schemaVersion && profileCount == 3U &&
           fingerprintCount == profileCount &&
           profileCoverageMask == allProfilesMask &&
           profileIdentityOrder[0] == 0U && profileIdentityOrder[1] == 1U &&
           profileIdentityOrder[2] == 2U && waveformCount > 0U &&
           descriptorCount > 0U && waveformCount == descriptorCount &&
           catalogEntryCount > 0U &&
           completeProfileSet && immutablePublication &&
           decodedWaveformsOwned && pointerFreeMetadata &&
           exactGeometryValidated && deterministicOrdering &&
           catalogIdentityBound &&
           preparationOffRealtime && ownerMediaExternal &&
           profileIdentityBound;
  }
};

struct Vsc32ProfileTableGeometry {
  std::uint16_t toneCount{};
  std::uint16_t multisampleCount{};
  std::uint16_t descriptorCount{};
  std::uint16_t mappedPatchCount{};
  GsToneMap routeMap{GsToneMap::sc88};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return toneCount > 0U && multisampleCount > 0U && descriptorCount > 0U &&
           mappedPatchCount > 0U &&
           static_cast<std::uint8_t>(routeMap) <=
               static_cast<std::uint8_t>(GsToneMap::sc8820);
  }
};

// Pointer-free decoded WaveSet geometry. These constants describe the
// clean-room table boundary only; they do not publish owner bytes or imply
// that the private renderer equations have been recovered. Profile table
// cardinalities are included so preparation cannot silently drift from the
// three recovered VSC software profiles.
struct Vsc32WaveSetGeometryContract {
  std::uint32_t headerBytes{0x34U};
  std::uint32_t toneTableOffset{0x34U};
  std::uint32_t toneStride{216U};
  std::uint32_t multisampleTableOffset{0x4f1d4U};
  std::uint32_t multisampleStride{60U};
  std::uint32_t descriptorTableOffset{0x56704U};
  std::uint32_t descriptorStride{16U};
  std::uint32_t variationTableOffset{0x5c4c4U};
  std::uint32_t variationEntryCount{128U * 128U};
  std::uint32_t variationEntryBytes{2U};
  Vsc32ProfileTableGeometry sc55{486U, 231U, 605U, 384U,
                                 GsToneMap::sc88};
  Vsc32ProfileTableGeometry sc88{783U, 342U, 910U, 576U,
                                 GsToneMap::sc88Pro};
  Vsc32ProfileTableGeometry sc88pro{1220U, 458U, 1110U, 932U,
                                    GsToneMap::sc8820};
  bool decodedBoundsChecked{true};
  bool tableCountsChecked{true};
  bool variationReferencesBounded{true};
  bool pcmRangeChecked{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return headerBytes == 0x34U && toneTableOffset == headerBytes &&
           toneStride == 216U && multisampleTableOffset > toneTableOffset &&
           multisampleStride == 60U && descriptorTableOffset >
               multisampleTableOffset && descriptorStride == 16U &&
           variationTableOffset > descriptorTableOffset &&
           variationEntryCount == 16384U && variationEntryBytes == 2U &&
           sc55.valid() && sc88.valid() && sc88pro.valid() &&
           decodedBoundsChecked && tableCountsChecked &&
           variationReferencesBounded && pcmRangeChecked;
  }
};

// Distribution boundary for the clean-room backend. The runtime may consume
// user-supplied owner media during off-thread preparation, but the ROMnezia
// package itself contains only metadata, schemas, and independently authored
// code and remains usable without that media.
struct Vsc32PackagingBoundaryContract {
  bool proprietaryPayloadExcluded{true};
  bool externalMediaHookOnly{true};
  bool metadataOnlyManifest{true};
  bool packageAuditImplemented{true};
  bool emptyProfileInstallSupported{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return proprietaryPayloadExcluded && externalMediaHookOnly &&
           metadataOnlyManifest && packageAuditImplemented &&
           emptyProfileInstallSupported;
  }
};

// WinMM short-message/SysEx ingress is an integration facade, not a private
// VxD wire-format claim.  Keep its bounded, FIFO, copy-before-enqueue
// requirements typed and expose a platform-neutral queue that can be driven
// by a host adapter without putting Win32 types on the ADEL boundary.
struct Vsc32DriverIngressContract {
  bool shortMessagesBounded{true};
  bool sysexCopiedBeforeEnqueue{true};
  bool sourcePortPreserved{true};
  bool callbackOrderPreserved{true};
  bool lifecycleInstanceLimitBounded{true};
  bool longMessageSlotsBounded{true};
  bool platformNeutralFacadeImplemented{true};
  bool timestampCutoffDrainImplemented{true};
  bool timestampToSampleProjectionImplemented{true};
  bool batchMaterializationTransactional{true};
  bool batchCapacityBounded{true};
  bool unavailablePathReported{true};
  bool renderEventSourcePortCarried{true};
  bool renderEventSourcePortValidated{true};
  bool sysexShapeValidated{true};
  bool routedSourcePortConsistency{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return shortMessagesBounded && sysexCopiedBeforeEnqueue &&
           sourcePortPreserved &&
           callbackOrderPreserved && lifecycleInstanceLimitBounded &&
           longMessageSlotsBounded &&
           platformNeutralFacadeImplemented && timestampCutoffDrainImplemented &&
           timestampToSampleProjectionImplemented &&
           batchMaterializationTransactional &&
           batchCapacityBounded &&
           unavailablePathReported && renderEventSourcePortCarried &&
           renderEventSourcePortValidated && sysexShapeValidated &&
           routedSourcePortConsistency;
  }
};

enum class Vsc32IngressResult : std::uint8_t {
  accepted,
  invalid,
  full,
  unavailable,
};

// Fixed-capacity, platform-neutral ingress queue.  A WinMM callback (or an
// offline test producer) copies its bytes into this queue, then a scheduler
// drains the resulting FIFO into ADEL RenderEvents.  All storage is owned by
// the facade; enqueue/dequeue perform no allocation, locking, or I/O.
struct Vsc32IngressEvent {
  std::uint8_t sourcePort{};
  RenderEvent event{};
  std::array<std::uint8_t, Vsc32EventSchedulerContract::longMessageBytes>
      sysexStorage{};
};

class Vsc32DriverIngressFacade final {
public:
  static constexpr std::size_t queueCapacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  static constexpr std::size_t sysexCapacity =
      Vsc32EventSchedulerContract::longMessageBytes;
  static constexpr std::uint8_t maximumInstances =
      Vsc32DriverLifecycleContract::maximumInstances;

  Vsc32DriverIngressFacade() noexcept = default;
  ~Vsc32DriverIngressFacade() { shutdown(); }
  Vsc32DriverIngressFacade(const Vsc32DriverIngressFacade&) = delete;
  Vsc32DriverIngressFacade& operator=(const Vsc32DriverIngressFacade&) = delete;

  [[nodiscard]] bool initialize() noexcept {
    if (lifecycle_ != Vsc32LifecycleState::cold &&
        lifecycle_ != Vsc32LifecycleState::shutdown)
      return false;
    if (openInstances_ >= maximumInstances) return false;
    ++openInstances_;
    lifecycle_ = Vsc32LifecycleState::initialized;
    return true;
  }

  [[nodiscard]] bool suspend() noexcept {
    if (lifecycle_ != Vsc32LifecycleState::initialized &&
        lifecycle_ != Vsc32LifecycleState::resumed)
      return false;
    lifecycle_ = Vsc32LifecycleState::suspended;
    return true;
  }

  [[nodiscard]] bool resume() noexcept {
    if (lifecycle_ != Vsc32LifecycleState::initialized &&
        lifecycle_ != Vsc32LifecycleState::suspended)
      return false;
    lifecycle_ = Vsc32LifecycleState::resumed;
    return true;
  }

  void shutdown() noexcept {
    if (lifecycle_ == Vsc32LifecycleState::cold ||
        lifecycle_ == Vsc32LifecycleState::shutdown)
      return;
    clear();
    if (openInstances_ != 0U) --openInstances_;
    lifecycle_ = Vsc32LifecycleState::shutdown;
  }

  [[nodiscard]] Vsc32LifecycleState lifecycle() const noexcept {
    return lifecycle_;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }

  [[nodiscard]] std::uint64_t droppedCount() const noexcept {
    return droppedCount_;
  }

  [[nodiscard]] Vsc32IngressResult submitShort(
      const std::uint8_t sourcePort, const std::uint32_t timestampMs,
      const std::span<const std::uint8_t> message) noexcept {
    if (!accepting()) return Vsc32IngressResult::unavailable;
    if (sourcePort >= midiPortCount ||
        !Vsc32Midi1MessageContract::valid(message))
      return Vsc32IngressResult::invalid;
    auto* slot = reserve();
    if (slot == nullptr) return Vsc32IngressResult::full;
    slot->sourcePort = sourcePort;
    slot->event = {};
    slot->event.sampleOffset = timestampMs;
    slot->event.type = EventType::midi1;
    slot->event.sourcePort = sourcePort;
    slot->event.midiSize = static_cast<std::uint8_t>(message.size());
    for (std::size_t index = 0U; index < message.size(); ++index)
      slot->event.midi[index] = message[index];
    commit();
    return Vsc32IngressResult::accepted;
  }

  [[nodiscard]] Vsc32IngressResult submitSysEx(
      const std::uint8_t sourcePort, const std::uint32_t timestampMs,
      const std::span<const std::uint8_t> message) noexcept {
    if (!accepting()) return Vsc32IngressResult::unavailable;
    if (sourcePort >= midiPortCount || message.empty() ||
        message.size() > sysexCapacity ||
        !classifyVsc32SysEx(message).valid())
      return Vsc32IngressResult::invalid;
    if (longCount_ >= Vsc32EventSchedulerContract::longMessageSlots) {
      ++droppedCount_;
      return Vsc32IngressResult::full;
    }
    auto* slot = reserve();
    if (slot == nullptr) return Vsc32IngressResult::full;
    slot->sourcePort = sourcePort;
    slot->event = {};
    slot->event.sampleOffset = timestampMs;
    slot->event.type = EventType::sysex;
    slot->event.sourcePort = sourcePort;
    for (std::size_t index = 0U; index < message.size(); ++index)
      slot->sysex[index] = message[index];
    slot->event.sysex = std::span<const std::uint8_t>{slot->sysex}.first(
        message.size());
    commit(true);
    return Vsc32IngressResult::accepted;
  }

  [[nodiscard]] bool tryDequeue(Vsc32IngressEvent& result) noexcept {
    if (count_ == 0U) return false;
    auto& slot = slots_[head_];
    result.sourcePort = slot.sourcePort;
    result.event = slot.event;
    if (slot.event.type == EventType::sysex) {
      const auto bytes = slot.event.sysex.size();
      for (std::size_t index = 0U; index < bytes; ++index)
        result.sysexStorage[index] = slot.sysex[index];
      result.event.sysex = std::span<const std::uint8_t>{result.sysexStorage}
          .first(bytes);
      if (longCount_ != 0U) --longCount_;
    } else {
      result.event.sysex = {};
    }
    head_ = (head_ + 1U) % queueCapacity;
    --count_;
    return true;
  }

  // Drain only events whose ingress timestamp is at or before the caller's
  // cutoff.  The head remains untouched when the next FIFO event is newer;
  // this makes the documented inclusive cutoff deterministic without sorting
  // or allocating on the realtime side.
  [[nodiscard]] bool tryDequeueUntil(const std::uint32_t cutoffMs,
                                     Vsc32IngressEvent& result) noexcept {
    if (count_ == 0U || slots_[head_].event.sampleOffset > cutoffMs)
      return false;
    return tryDequeue(result);
  }

  [[nodiscard]] std::size_t drainUntil(
      const std::uint32_t cutoffMs,
      const std::span<Vsc32IngressEvent> output) noexcept {
    std::size_t drained = 0U;
    while (drained < output.size() &&
           tryDequeueUntil(cutoffMs, output[drained]))
      ++drained;
    return drained;
  }

  void clear() noexcept {
    head_ = 0U;
    tail_ = 0U;
    count_ = 0U;
    longCount_ = 0U;
    droppedCount_ = 0U;
  }

private:
  struct Slot {
    std::uint8_t sourcePort{};
    RenderEvent event{};
    std::array<std::uint8_t, sysexCapacity> sysex{};
  };

  [[nodiscard]] bool accepting() const noexcept {
    return lifecycle_ == Vsc32LifecycleState::initialized ||
           lifecycle_ == Vsc32LifecycleState::resumed;
  }

  [[nodiscard]] Slot* reserve() noexcept {
    if (count_ >= queueCapacity) {
      ++droppedCount_;
      return nullptr;
    }
    return &slots_[tail_];
  }

  void commit(const bool longMessage = false) noexcept {
    tail_ = (tail_ + 1U) % queueCapacity;
    ++count_;
    if (longMessage) ++longCount_;
  }

  inline static std::uint8_t openInstances_{};
  Vsc32LifecycleState lifecycle_{Vsc32LifecycleState::cold};
  std::array<Slot, queueCapacity> slots_{};
  std::size_t head_{};
  std::size_t tail_{};
  std::size_t count_{};
  std::size_t longCount_{};
  std::uint64_t droppedCount_{};
};

// WinMM/VxD ingress timestamps are milliseconds, while ADEL render events are
// sample offsets.  This adapter performs the explicit integer conversion at
// the integration boundary; no wall-clock or host-device state enters the
// renderer.
class Vsc32IngressTimestampConverter final {
public:
  [[nodiscard]] static bool toSampleOffset(
      const std::uint32_t timestampMs, const Vsc32SampleRate sampleRate,
      std::uint32_t& sampleOffset) noexcept {
    std::uint64_t rate = 0U;
    switch (sampleRate) {
      case Vsc32SampleRate::hz11025: rate = 11'025U; break;
      case Vsc32SampleRate::hz22050: rate = 22'050U; break;
      case Vsc32SampleRate::hz44100: rate = 44'100U; break;
    }
    if (rate == 0U) return false;
    const auto samples = static_cast<std::uint64_t>(timestampMs) * rate /
        1'000U;
    if (samples > 0xffff'ffffULL) return false;
    sampleOffset = static_cast<std::uint32_t>(samples);
    return true;
  }

  [[nodiscard]] static bool materialize(
      const Vsc32IngressEvent& ingress,
      const Vsc32SampleRate sampleRate,
      RenderEvent& output) noexcept {
    if (ingress.sourcePort >= midiPortCount ||
        ingress.event.sourcePort != ingress.sourcePort)
      return false;
    if (ingress.event.type == EventType::midi1) {
      if (ingress.event.midiSize > ingress.event.midi.size() ||
          !Vsc32Midi1MessageContract::valid(
              std::span<const std::uint8_t>{ingress.event.midi}
                  .first(ingress.event.midiSize)))
        return false;
    } else if (ingress.event.type == EventType::sysex) {
      if (ingress.event.sysex.empty() ||
          ingress.event.sysex.size() > Vsc32EventSchedulerContract::longMessageBytes ||
          !classifyVsc32SysEx(ingress.event.sysex).valid())
        return false;
    } else {
      return false;
    }
    std::uint32_t offset = 0U;
    if (!toSampleOffset(ingress.event.sampleOffset, sampleRate, offset))
      return false;
    output = ingress.event;
    output.sampleOffset = offset;
    output.sourcePort = ingress.sourcePort;
    return true;
  }

  // Routed materialization preserves the ingress source port alongside the
  // converted ADEL event.  Unlike the legacy RenderEvent-only overload, this
  // value owns copied SysEx storage, so the result remains valid after the
  // queue slot or callback buffer is reused.
  struct RoutedEvent final {
    std::uint8_t sourcePort{};
    RenderEvent event{};
    std::array<std::uint8_t,
               Vsc32EventSchedulerContract::longMessageBytes>
        sysexStorage{};

    [[nodiscard]] bool valid() const noexcept {
      if (sourcePort >= midiPortCount || event.sourcePort != sourcePort)
        return false;
      if (event.type == EventType::midi1)
        return event.midiSize <= event.midi.size() &&
            Vsc32Midi1MessageContract::valid(
                std::span<const std::uint8_t>{event.midi}.first(
                    event.midiSize));
      return event.type == EventType::sysex && !event.sysex.empty() &&
          event.sysex.size() <= sysexStorage.size() &&
          classifyVsc32SysEx(event.sysex).valid();
    }
  };

  [[nodiscard]] static bool materializeRouted(
      const Vsc32IngressEvent& ingress, const Vsc32SampleRate sampleRate,
      RoutedEvent& output) noexcept {
    if (ingress.sourcePort >= midiPortCount) return false;
    RenderEvent converted;
    if (!materialize(ingress, sampleRate, converted)) return false;
    output = {};
    output.sourcePort = ingress.sourcePort;
    output.event = converted;
    output.event.sourcePort = ingress.sourcePort;
    if (converted.type == EventType::sysex) {
      if (converted.sysex.size() > output.sysexStorage.size()) return false;
      for (std::size_t index = 0U; index < converted.sysex.size(); ++index)
        output.sysexStorage[index] = converted.sysex[index];
      output.event.sysex = std::span<const std::uint8_t>{output.sysexStorage}
          .first(converted.sysex.size());
    } else {
      output.event.sysex = {};
    }
    return output.valid();
  }

  [[nodiscard]] static bool materializeRoutedBatch(
      const std::span<const Vsc32IngressEvent> ingress,
      const Vsc32SampleRate sampleRate,
      const std::span<RoutedEvent> output) noexcept {
    if (ingress.size() > Vsc32EventSchedulerContract::shortQueueCapacity ||
        output.size() < ingress.size())
      return false;
    // Preflight every event into caller-independent scratch before touching
    // the destination. A malformed or out-of-order tail must not leave a
    // partially materialized routed batch visible to the renderer.
    RoutedEvent candidate;
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < ingress.size(); ++index) {
      if (!materializeRouted(ingress[index], sampleRate, candidate))
        return false;
      if (!first && candidate.event.sampleOffset < previousOffset)
        return false;
      previousOffset = candidate.event.sampleOffset;
      first = false;
    }
    for (std::size_t index = 0U; index < ingress.size(); ++index)
      if (!materializeRouted(ingress[index], sampleRate, output[index]))
        return false;
    return true;
  }

  [[nodiscard]] static bool materializeBatch(
      const std::span<const Vsc32IngressEvent> ingress,
      const Vsc32SampleRate sampleRate,
      const std::span<RenderEvent> output) noexcept {
    if (ingress.size() > Vsc32EventSchedulerContract::shortQueueCapacity ||
        output.size() < ingress.size())
      return false;
    // Validate the complete batch before writing caller-owned output. This
    // gives the conversion boundary the same transactional behavior as the
    // realtime projection consumers.
    RenderEvent candidate;
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < ingress.size(); ++index) {
      if (!materialize(ingress[index], sampleRate, candidate)) return false;
      if (!first && candidate.sampleOffset < previousOffset) return false;
      previousOffset = candidate.sampleOffset;
      first = false;
    }
    for (std::size_t index = 0U; index < ingress.size(); ++index)
      if (!materialize(ingress[index], sampleRate, output[index])) return false;
    return true;
  }
};

// The owner API documents MIDI-to-audio conversion.  This facade supplies the
// native, deterministic block-splitting operation while keeping job
// scheduling and output-buffer ownership outside the realtime instance.
struct Vsc32OfflineRenderContract {
  bool ownerConversionOperationDocumented{true};
  bool deterministicBlockRendererAvailable{true};
  bool schedulingOutsideRealtime{true};
  bool nativeOfflineRendererImplemented{true};
  bool splitBlockEquivalenceCovered{true};
  bool allocationFree{true};
  bool unavailablePathReported{true};
  bool sourcePortValidated{true};
  bool eventShapeValidated{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return ownerConversionOperationDocumented &&
           deterministicBlockRendererAvailable && schedulingOutsideRealtime &&
           nativeOfflineRendererImplemented && splitBlockEquivalenceCovered &&
           allocationFree && unavailablePathReported && sourcePortValidated &&
           eventShapeValidated;
  }
};

// Offline VSC32 scheduling uses one fixed-duration block at each supported
// rate: 125 frames at 11.025 kHz, 250 at 22.05 kHz, and 500 at 44.1 kHz.
// The owner phase selector also exposes a bounded 441-block (five-second)
// fade. These are timing contracts only; they do not imply owner DSP parity.
struct Vsc32OfflineTimingContract {
  static constexpr std::uint16_t frames11025 = 125U;
  static constexpr std::uint16_t frames22050 = 250U;
  static constexpr std::uint16_t frames44100 = 500U;
  static constexpr std::uint16_t fadeBlocks = 441U;

  bool fixedRateBlocks{true};
  bool equalWallClockDuration{true};
  bool synchronousEventsBeforeBlock{true};
  bool phaseGateStartsAtUnity{true};
  bool phaseFadeIsBounded{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return frames11025 * 4U == frames22050 * 2U &&
           frames22050 * 2U == frames44100 && fadeBlocks == 441U &&
           fixedRateBlocks && equalWallClockDuration &&
           synchronousEventsBeforeBlock && phaseGateStartsAtUnity &&
           phaseFadeIsBounded && allocationFree;
  }

  [[nodiscard]] static constexpr std::uint16_t blockFrames(
      const Vsc32SampleRate rate) noexcept {
    switch (rate) {
      case Vsc32SampleRate::hz11025: return frames11025;
      case Vsc32SampleRate::hz22050: return frames22050;
      case Vsc32SampleRate::hz44100: return frames44100;
    }
    return 0U;
  }
};

// Value-only owner phase gate used by the offline facade. Selector 1 is the
// idle unity phase; selector 2 starts a 1/441 decrement per block. Keeping
// this state separate makes scheduler cadence testable without coupling it to
// private renderer buffers.
class Vsc32OfflinePhaseState final {
public:
  [[nodiscard]] bool select(const std::uint8_t selector) noexcept {
    if (selector == 1U) {
      phase_ = 1.0F;
      decrement_ = 0.0F;
      active_ = false;
      return true;
    }
    if (selector == 2U) {
      phase_ = 1.0F;
      decrement_ = 1.0F / 441.0F;
      active_ = true;
      return true;
    }
    return false;
  }

  [[nodiscard]] bool advanceBlock() noexcept {
    if (!active_) return true;
    phase_ = std::max(0.0F, phase_ - decrement_);
    if (phase_ == 0.0F) active_ = false;
    return std::isfinite(phase_);
  }

  [[nodiscard]] float phase() const noexcept { return phase_; }
  [[nodiscard]] float decrement() const noexcept { return decrement_; }
  [[nodiscard]] bool active() const noexcept { return active_; }

private:
  float phase_{1.0F};
  float decrement_{};
  bool active_{};
};

// Offline job facade.  The caller owns the output buffers and event bundle;
// this class only performs bounded block splitting and invokes the ADEL
// EngineInstance.  It is deliberately stateless between calls so a fresh
// process can reproduce the same PCM for the same prepared model and events.
class Vsc32OfflineRenderFacade final {
public:
  [[nodiscard]] RenderStatus render(
      EngineInstance& instance, const std::span<const RenderEvent> events,
      const std::span<float> left, const std::span<float> right,
      const Vsc32SampleRate rate) noexcept {
    const auto blockSize = Vsc32OfflineTimingContract::blockFrames(rate);
    if (blockSize == 0U) return RenderStatus::invalidBuffer;
    return render(instance, events, left, right,
                  static_cast<std::uint32_t>(blockSize));
  }

  [[nodiscard]] RenderStatus render(
      EngineInstance& instance, const std::span<const RenderEvent> events,
      const std::span<float> left, const std::span<float> right,
      const std::uint32_t blockSize) noexcept {
    if (blockSize == 0U || left.size() != right.size() ||
        events.size() > Vsc32EventSchedulerContract::shortQueueCapacity)
      return RenderStatus::invalidBuffer;

    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (const auto& event : events) {
      if (event.sourcePort >= midiPortCount)
        return RenderStatus::unsupportedEvent;
      if (event.type == EventType::midi1) {
        if (event.midiSize > event.midi.size() ||
            !Vsc32Midi1MessageContract::valid(
                std::span<const std::uint8_t>{event.midi}.first(
                    event.midiSize)))
          return RenderStatus::unsupportedEvent;
      } else if (event.type == EventType::sysex) {
        if (event.sysex.empty() ||
            event.sysex.size() > Vsc32EventSchedulerContract::longMessageBytes ||
            !classifyVsc32SysEx(event.sysex).valid())
          return RenderStatus::unsupportedEvent;
      } else {
        return RenderStatus::unsupportedEvent;
      }
      if (event.sampleOffset > left.size() ||
          (!first && event.sampleOffset < previousOffset))
        return event.sampleOffset > left.size()
            ? RenderStatus::invalidBuffer
            : RenderStatus::eventOrderViolation;
      previousOffset = event.sampleOffset;
      first = false;
    }

    std::size_t eventIndex = 0U;
    std::size_t frame = 0U;
    while (frame < left.size()) {
      const auto remaining = left.size() - frame;
      const auto frames = remaining < blockSize
          ? remaining
          : static_cast<std::size_t>(blockSize);
      const auto end = frame + frames;
      std::size_t localCount = 0U;
      while (eventIndex < events.size() &&
             (events[eventIndex].sampleOffset < end ||
              (end == left.size() &&
               events[eventIndex].sampleOffset == end))) {
        if (events[eventIndex].sampleOffset < frame ||
            localCount >= localEvents_.size())
          return RenderStatus::eventOrderViolation;
        localEvents_[localCount] = events[eventIndex];
        localEvents_[localCount].sampleOffset = static_cast<std::uint32_t>(
            events[eventIndex].sampleOffset - frame);
        ++localCount;
        ++eventIndex;
      }
      const auto status = instance.render({
          left.subspan(frame, frames), right.subspan(frame, frames),
          std::span<const RenderEvent>{localEvents_}.first(localCount)});
      if (status != RenderStatus::ok) return status;
      frame = end;
    }
    return eventIndex == events.size() ? RenderStatus::ok
                                       : RenderStatus::eventOrderViolation;
  }

private:
  std::array<RenderEvent, Vsc32EventSchedulerContract::shortQueueCapacity>
      localEvents_{};
};

// The guest-side PCM oracle is a verification artifact, not an audio-thread
// dependency.  The current evidence is host-captured/comparison-only; retain
// the event-bundle and format requirements so a future oracle can be adopted
// without changing the native renderer contract.
struct Vsc32VerificationOracleContract {
  bool hostCaptureIsComparisonOnly{true};
  bool guestPcmOracleAvailable{false};
  bool eventBundleHashBound{true};
  bool midiPayloadHashBounded{true};
  bool malformedEventRejected{true};
  bool formatAndFrameCountRecorded{true};
  bool repeatabilityReceiptRequired{true};
  bool repeatabilityAttestationRequired{true};
  bool receiptBuilderImplemented{true};
  bool unavailablePathReported{true};
  bool finitePcmRequired{true};
  bool eventBundleCapacityBounded{true};
  bool nonEmptyPcmRequired{true};
  bool nonZeroFrameCountRequired{true};
  bool eventOffsetsBoundToPcm{true};
  bool eventOffsetsMonotonic{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return hostCaptureIsComparisonOnly && eventBundleHashBound &&
           midiPayloadHashBounded &&
           malformedEventRejected && formatAndFrameCountRecorded &&
           repeatabilityReceiptRequired && repeatabilityAttestationRequired &&
           receiptBuilderImplemented &&
           unavailablePathReported && finitePcmRequired &&
             eventBundleCapacityBounded && nonEmptyPcmRequired &&
             nonZeroFrameCountRequired &&
             eventOffsetsBoundToPcm && eventOffsetsMonotonic;
  }

  [[nodiscard]] constexpr bool strictGuestOracleReady() const noexcept {
    return valid() && guestPcmOracleAvailable;
  }
};

// Stable comparison receipt for an offline render. The event hash binds the
// exact MIDI/SysEx bundle; the PCM hash binds the interleaved float output;
// format and frame count prevent accidental comparisons of unlike captures.
// It is usable for host evidence today and can mark a future guest capture.
struct Vsc32VerificationReceipt {
  std::uint64_t eventBundleHash{};
  std::uint64_t pcmHash{};
  std::uint32_t sampleRate{};
  std::uint8_t channels{};
  std::uint64_t frameCount{};
  // Persist the bound checked while building the receipt so a serialized or
  // externally supplied receipt can still prove event-to-frame containment.
  // A boundary event at exactly frameCount is valid.
  std::uint64_t maximumEventOffset{};
  bool guestPcmSource{};
  bool repeatable{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return eventBundleHash != 0U && pcmHash != 0U &&
           Vsc32AudioSinkContract::supportsSampleRate(sampleRate) &&
           channels == 2U && frameCount != 0U &&
           maximumEventOffset <= frameCount && repeatable;
  }

  [[nodiscard]] static std::uint64_t hashEvents(
      const std::span<const RenderEvent> events) noexcept {
    if (events.size() > Vsc32EventSchedulerContract::shortQueueCapacity)
      return 0U;
    constexpr std::uint64_t offset = 1469598103934665603ULL;
    constexpr std::uint64_t prime = 1099511628211ULL;
    auto hash = offset;
    std::uint32_t previousOffset = 0U;
    bool firstEvent = true;
    const auto add = [&hash](const std::uint8_t value) noexcept {
      hash ^= value;
      hash *= prime;
    };
    for (const auto& event : events) {
      // Source-port identity is part of the event bundle.  A port-B event
      // can address a different GS module/per-part state, so omitting it
      // would allow unlike multi-module captures to share an oracle hash.
      if (event.sourcePort >= midiPortCount) return 0U;
      if (!firstEvent && event.sampleOffset < previousOffset) return 0U;
      previousOffset = event.sampleOffset;
      firstEvent = false;
      for (std::size_t shift = 0U; shift < sizeof(event.sampleOffset); ++shift)
        add(static_cast<std::uint8_t>(event.sampleOffset >> (shift * 8U)));
      add(event.sourcePort);
      add(static_cast<std::uint8_t>(event.type));
      if (event.type == EventType::midi1) {
        if (event.midiSize > event.midi.size() ||
            !Vsc32Midi1MessageContract::valid(
                std::span<const std::uint8_t>{event.midi}.first(
                    event.midiSize)))
          return 0U;
        add(event.midiSize);
        for (std::size_t index = 0U; index < event.midiSize; ++index)
          add(event.midi[index]);
      } else if (event.type == EventType::sysex) {
        if (event.sysex.empty() ||
            event.sysex.size() > Vsc32EventSchedulerContract::longMessageBytes ||
            !classifyVsc32SysEx(event.sysex).valid())
          return 0U;
        const auto sysexSize = event.sysex.size();
        for (std::size_t shift = 0U; shift < sizeof(sysexSize); ++shift)
          add(static_cast<std::uint8_t>(sysexSize >> (shift * 8U)));
        for (const auto value : event.sysex) add(value);
        continue;
      } else {
        return 0U;
      }
    }
    return hash;
  }

  [[nodiscard]] static std::uint64_t hashPcm(
      const std::span<const float> left,
      const std::span<const float> right) noexcept {
    constexpr std::uint64_t offset = 1469598103934665603ULL;
    constexpr std::uint64_t prime = 1099511628211ULL;
    auto hash = offset;
    const auto add = [&hash](const std::uint32_t value) noexcept {
      for (std::size_t shift = 0U; shift < sizeof(value); ++shift) {
        hash ^= static_cast<std::uint8_t>(value >> (shift * 8U));
        hash *= prime;
      }
    };
    if (left.size() != right.size() || left.empty()) return 0U;
    for (std::size_t index = 0U; index < left.size(); ++index) {
      if (!std::isfinite(left[index]) || !std::isfinite(right[index])) return 0U;
      add(std::bit_cast<std::uint32_t>(left[index]));
      add(std::bit_cast<std::uint32_t>(right[index]));
    }
    return hash;
  }

  [[nodiscard]] static Vsc32VerificationReceipt build(
      const std::span<const RenderEvent> events,
      const std::span<const float> left, const std::span<const float> right,
    const std::uint32_t rate, const bool guestSource = false,
      const bool repeatable = false) noexcept {
    auto eventHash = hashEvents(events);
    std::uint64_t maximumEventOffset = 0U;
    if (eventHash != 0U)
      for (const auto& event : events) {
        if (event.sampleOffset > left.size()) {
          eventHash = 0U;
          break;
        }
        maximumEventOffset = std::max<std::uint64_t>(
            maximumEventOffset, event.sampleOffset);
      }
    return {eventHash, hashPcm(left, right), rate, 2U, left.size(),
            maximumEventOffset, guestSource, repeatable};
  }

  [[nodiscard]] constexpr bool sameStream(
      const Vsc32VerificationReceipt& other) const noexcept {
    return eventBundleHash == other.eventBundleHash &&
           pcmHash == other.pcmHash && sampleRate == other.sampleRate &&
           channels == other.channels && frameCount == other.frameCount &&
           maximumEventOffset == other.maximumEventOffset;
  }

  // Stable identity for binding a parity claim to this exact receipt without
  // retaining the event bundle or PCM payload in the ADEL contract. Invalid
  // receipts deliberately have no bindable identity.
  [[nodiscard]] constexpr std::uint64_t evidenceFingerprint() const noexcept {
    if (!valid()) return 0U;
    constexpr std::uint64_t offset = 1469598103934665603ULL;
    constexpr std::uint64_t prime = 1099511628211ULL;
    auto hash = offset;
    const auto add = [&hash](const std::uint8_t value) constexpr noexcept {
      hash ^= value;
      hash *= prime;
    };
    const auto add64 = [&add](const std::uint64_t value) constexpr noexcept {
      for (std::size_t shift = 0U; shift < sizeof(value); ++shift)
        add(static_cast<std::uint8_t>(value >> (shift * 8U)));
    };
    add64(eventBundleHash);
    add64(pcmHash);
    add64(sampleRate);
    add(channels);
    add64(frameCount);
    add64(maximumEventOffset);
    add(static_cast<std::uint8_t>(guestPcmSource));
    add(static_cast<std::uint8_t>(repeatable));
    return hash == 0U ? 1U : hash;
  }
};

enum class Vsc32OracleComparisonStatus : std::uint8_t {
  notComparable,
  exactMatch,
  eventBundleMismatch,
  formatMismatch,
  pcmMismatch,
};

struct Vsc32OracleComparisonResult {
  Vsc32OracleComparisonStatus status{
      Vsc32OracleComparisonStatus::notComparable};
  bool hostReceiptValid{};
  bool guestReceiptValid{};
  bool guestSourceConfirmed{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    switch (status) {
      case Vsc32OracleComparisonStatus::notComparable:
        return !hostReceiptValid || !guestReceiptValid ||
            !guestSourceConfirmed;
      case Vsc32OracleComparisonStatus::exactMatch:
      case Vsc32OracleComparisonStatus::eventBundleMismatch:
      case Vsc32OracleComparisonStatus::formatMismatch:
      case Vsc32OracleComparisonStatus::pcmMismatch:
        return hostReceiptValid && guestReceiptValid &&
            guestSourceConfirmed;
    }
    return false;
  }

  [[nodiscard]] constexpr bool exact() const noexcept {
    return valid() && status == Vsc32OracleComparisonStatus::exactMatch;
  }
};

// Hash-only comparison gate for a future guest PCM capture.  A guest receipt
// must identify itself as guest-sourced and agree on the event bundle, sink
// format, frame count, and PCM hash before it can be considered exact.
class Vsc32OracleComparator final {
public:
  [[nodiscard]] static Vsc32OracleComparisonResult compare(
      const Vsc32VerificationReceipt& host,
      const Vsc32VerificationReceipt& guest) noexcept {
    Vsc32OracleComparisonResult result;
    result.hostReceiptValid = host.valid();
    result.guestReceiptValid = guest.valid();
    result.guestSourceConfirmed = guest.guestPcmSource;
    if (!result.hostReceiptValid || !result.guestReceiptValid ||
        !result.guestSourceConfirmed)
      return result;
    if (host.sampleRate != guest.sampleRate || host.channels != guest.channels ||
        host.frameCount != guest.frameCount ||
        host.maximumEventOffset != guest.maximumEventOffset) {
      result.status = Vsc32OracleComparisonStatus::formatMismatch;
      return result;
    }
    if (host.eventBundleHash != guest.eventBundleHash) {
      result.status = Vsc32OracleComparisonStatus::eventBundleMismatch;
      return result;
    }
    result.status = host.pcmHash == guest.pcmHash
        ? Vsc32OracleComparisonStatus::exactMatch
        : Vsc32OracleComparisonStatus::pcmMismatch;
    return result;
  }
};

// Input topology recovered for the modulation/LFO path.  The contract names
// the accepted controls while deliberately leaving private oscillator curves
// and renderer voice joins as separate parity work.
struct Vsc32ModulationInputContract {
  bool modulationWheelCc1{true};
  bool pitchBend{true};
  bool channelPressure{true};
  std::uint8_t documentedVibratoNrpnCount{3};
  bool toneLfoFieldsExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return modulationWheelCc1 && pitchBend && channelPressure &&
           documentedVibratoNrpnCount == 3 && toneLfoFieldsExternal;
  }
};

struct Vsc32ModulationJoinContract {
  bool cc1Normalized{true};
  bool channelPressureNormalized{true};
  bool vibratoRateDepthDelayForwarded{true};
  bool allocationFree{true};
  bool ownerLfoEquationExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return cc1Normalized && channelPressureNormalized &&
           vibratoRateDepthDelayForwarded && allocationFree &&
           ownerLfoEquationExternal;
  }
};

// LFO parameter/runtime boundary recovered from the VSC32 voice workspace.
// The four waveform codes, phase/update timing, and fade progression are
// preserved as value-only state; waveform output equations remain owner data.
struct Vsc32LfoContract {
  static constexpr std::uint8_t waveformCount = 4U;

  bool fourWaveformCodes{true};
  bool phaseDenominatorBounded{true};
  bool updateIntervalBounded{true};
  bool fadeDurationBounded{true};
  bool phaseWraps{true};
  bool outputEquationExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return fourWaveformCodes && waveformCount == 4U &&
           phaseDenominatorBounded && updateIntervalBounded &&
           fadeDurationBounded && phaseWraps && outputEquationExternal &&
           allocationFree;
  }
};

struct Vsc32LfoDefinition {
  std::uint8_t waveform{};
  std::uint16_t phaseDenominator{1U};
  std::uint16_t updateInterval{1U};
  std::uint16_t fadeDuration{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return waveform < Vsc32LfoContract::waveformCount &&
           phaseDenominator != 0U && updateInterval != 0U;
  }
};

struct Vsc32LfoRuntimeFrame {
  std::uint8_t waveform{};
  std::uint16_t phase{};
  std::uint16_t phaseDenominator{1U};
  std::uint16_t samplesUntilUpdate{1U};
  float fade{};

  [[nodiscard]] bool valid() const noexcept {
    return waveform < Vsc32LfoContract::waveformCount &&
           phaseDenominator != 0U && phase < phaseDenominator &&
           samplesUntilUpdate != 0U && fade >= 0.0F && fade <= 1.0F;
  }
};

// Allocation-free phase/fade progression. No oscillator waveform is generated
// here; the owner renderer may consume the runtime frame and apply its own
// branch/output law after this state handoff.
class Vsc32LfoState final {
public:
  [[nodiscard]] bool start(const Vsc32LfoDefinition& definition) noexcept {
    if (!definition.valid()) return false;
    definition_ = definition;
    phase_ = 0U;
    samplesUntilUpdate_ = definition_.updateInterval;
    fadeSamples_ = 0U;
    active_ = true;
    return true;
  }

  void advance(const std::uint32_t samples) noexcept {
    if (!active_ || samples == 0U) return;
    const auto interval = static_cast<std::uint32_t>(definition_.updateInterval);
    const auto denominator = static_cast<std::uint32_t>(definition_.phaseDenominator);
    std::uint32_t updates{};
    if (samples >= samplesUntilUpdate_) {
      const auto remaining = samples - samplesUntilUpdate_;
      updates = 1U + remaining / interval;
      const auto remainder = remaining % interval;
      samplesUntilUpdate_ = static_cast<std::uint16_t>(
          remainder == 0U ? interval : interval - remainder);
    } else {
      samplesUntilUpdate_ = static_cast<std::uint16_t>(
          static_cast<std::uint32_t>(samplesUntilUpdate_) - samples);
    }
    phase_ = static_cast<std::uint16_t>(
        (static_cast<std::uint32_t>(phase_) + updates) % denominator);
    const auto consumed = std::min<std::uint32_t>(samples, fadeDuration());
    fadeSamples_ = std::min<std::uint32_t>(fadeSamples_ + consumed,
                                           fadeDuration());
  }

  [[nodiscard]] Vsc32LfoRuntimeFrame frame() const noexcept {
    const auto duration = fadeDuration();
    const auto fade = duration == 0U
        ? 1.0F
        : static_cast<float>(fadeSamples_) / static_cast<float>(duration);
    return {definition_.waveform, phase_, definition_.phaseDenominator,
            samplesUntilUpdate_, std::clamp(fade, 0.0F, 1.0F)};
  }

  [[nodiscard]] bool active() const noexcept { return active_; }

private:
  [[nodiscard]] std::uint32_t fadeDuration() const noexcept {
    return static_cast<std::uint32_t>(definition_.fadeDuration);
  }

  Vsc32LfoDefinition definition_{};
  std::uint16_t phase_{};
  std::uint16_t samplesUntilUpdate_{};
  std::uint32_t fadeSamples_{};
  bool active_{};
};

// RPN tuning join.  The reducer owns selector/latch semantics; this frame
// forwards the resolved bend sensitivity and fine/coarse tune values in their
// protocol domains, with explicit centre-relative deltas for a native owner
// conversion layer.  No undocumented cent or semitone law is inferred here.
struct Vsc32RpnTuningJoinContract {
  static constexpr std::uint16_t fineTuneCentre = 8192U;
  static constexpr std::uint8_t coarseTuneCentre = 64U;
  bool bendSensitivityForwarded{true};
  bool fineTuneForwarded{true};
  bool coarseTuneForwarded{true};
  bool centreRelativeDeltasExposed{true};
  bool receiveGatePreserved{true};
  bool allocationFree{true};
  bool ownerConversionExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return fineTuneCentre == 8192U && coarseTuneCentre == 64U &&
           bendSensitivityForwarded && fineTuneForwarded &&
           coarseTuneForwarded && centreRelativeDeltasExposed &&
           receiveGatePreserved && allocationFree && ownerConversionExternal;
  }
};

struct Vsc32RpnTuningFrame {
  std::uint8_t port{};
  std::uint8_t channel{};
  std::uint8_t pitchBendSensitivity{2};
  std::uint16_t fineTune{Vsc32RpnTuningJoinContract::fineTuneCentre};
  std::uint8_t coarseTune{Vsc32RpnTuningJoinContract::coarseTuneCentre};
  std::int16_t fineTuneDelta{};
  std::int8_t coarseTuneDelta{};
  bool accepted{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return port < midiPortCount && channel < midiChannelCount &&
           pitchBendSensitivity < 128U && fineTune <= 16383U &&
           coarseTune < 128U && fineTuneDelta >= -8192 &&
           fineTuneDelta <= 8191 && coarseTuneDelta >= -64 &&
           coarseTuneDelta <= 63;
  }
};

struct Vsc32RendererControlFrame;

class Vsc32RpnTuningJoin final {
public:
  [[nodiscard]] static Vsc32RpnTuningFrame resolve(
      const Vsc32RendererControlFrame& controls) noexcept;
};

struct Vsc32PortamentoJoinContract {
  bool startDeltaUsesSemitoneCents{true};
  bool targetIsZeroCents{true};
  bool durationIsExplicitSamples{true};
  bool receiveGatePreserved{true};
  bool allocationFree{true};
  bool ownerDurationAndInterpolationExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return startDeltaUsesSemitoneCents && targetIsZeroCents &&
           durationIsExplicitSamples && receiveGatePreserved && allocationFree &&
           ownerDurationAndInterpolationExternal;
  }
};

enum class Vsc32RendererJoinStatus : std::uint8_t {
  unproven,
  projected,
  partial,
  consumed,
};

// Control-by-control reconciliation between the complete ADEL reducer and the
// current audible alpha. "Projected" means the value is present in the
// pointer-free handoff cache but is not yet joined into the delegated DSP.
struct Vsc32RendererControlJoinContract {
  Vsc32RendererJoinStatus volumePanExpression{
      Vsc32RendererJoinStatus::consumed};
  Vsc32RendererJoinStatus pitchBendAndRpnTuning{
      Vsc32RendererJoinStatus::partial};
  Vsc32RendererJoinStatus effectSends{Vsc32RendererJoinStatus::consumed};
  Vsc32RendererJoinStatus holdPedal{Vsc32RendererJoinStatus::consumed};
  Vsc32RendererJoinStatus modulation{Vsc32RendererJoinStatus::projected};
  Vsc32RendererJoinStatus channelPressure{Vsc32RendererJoinStatus::projected};
  Vsc32RendererJoinStatus portamento{Vsc32RendererJoinStatus::projected};
  Vsc32RendererJoinStatus sostenuto{Vsc32RendererJoinStatus::projected};
  Vsc32RendererJoinStatus toneModifyNrpn{Vsc32RendererJoinStatus::projected};
  Vsc32RendererJoinStatus drumOverrides{Vsc32RendererJoinStatus::projected};
  Vsc32RendererJoinStatus channelModes{Vsc32RendererJoinStatus::projected};
  Vsc32RendererJoinStatus panicGenerations{
      Vsc32RendererJoinStatus::projected};
  Vsc32RendererJoinStatus receiveMasks{Vsc32RendererJoinStatus::projected};
  Vsc32RendererJoinStatus receiveChannelRouting{
      Vsc32RendererJoinStatus::projected};
  Vsc32RendererJoinStatus globalEffectSwitches{
      Vsc32RendererJoinStatus::partial};
  Vsc32RendererJoinStatus eqSwitch{Vsc32RendererJoinStatus::projected};
  // Master/performance gain and the stereo balance are applied by the native
  // VSC32 adapter after the delegated dry voice render.  This is a real
  // value-level join, distinct from the still-projected effect-filter flags.
  Vsc32RendererJoinStatus globalMasterMix{
      Vsc32RendererJoinStatus::consumed};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto statusValid = [](const Vsc32RendererJoinStatus status) noexcept {
      return static_cast<std::uint8_t>(status) <=
          static_cast<std::uint8_t>(Vsc32RendererJoinStatus::consumed);
    };
    return statusValid(volumePanExpression) &&
           statusValid(pitchBendAndRpnTuning) && statusValid(effectSends) &&
           statusValid(holdPedal) && statusValid(modulation) &&
           statusValid(channelPressure) && statusValid(portamento) &&
           statusValid(sostenuto) && statusValid(toneModifyNrpn) &&
           statusValid(drumOverrides) && statusValid(channelModes) &&
           statusValid(panicGenerations) &&
           statusValid(receiveMasks) && statusValid(globalEffectSwitches) &&
           statusValid(eqSwitch) &&
           statusValid(receiveChannelRouting) &&
           statusValid(globalMasterMix);
  }
};

// The global output controls are the first renderer join that can be applied
// without reaching back into the owner voice implementation.  The mix law is
// deliberately a balance law (unity at centre, one-sided attenuation at the
// extremes), so the VSC default master-pan value does not silently attenuate
// an otherwise unchanged stereo render.
struct Vsc32RendererMixJoinContract {
  bool masterVolumeGainApplied{true};
  // The recovered GS master-level handler stores the raw 7-bit value but
  // feeds the renderer with (value / 127)^2, not a linear fader.
  bool masterVolumeSquaredLawApplied{true};
  bool performanceVolumeGainApplied{true};
  bool masterPanBalanceApplied{true};
  bool sampleAccurateBoundaryApplied{true};
  bool finiteInputGuard{true};
  bool transactionalApply{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return masterVolumeGainApplied && masterVolumeSquaredLawApplied &&
           performanceVolumeGainApplied &&
           masterPanBalanceApplied && sampleAccurateBoundaryApplied &&
           finiteInputGuard && transactionalApply && allocationFree;
  }
};

struct Vsc32ResetSemanticsContract {
  static constexpr std::uint32_t gm1GuardMilliseconds = 50;

  bool resetReinitializesParts{true};
  bool resetClearsVoiceMembership{true};
  bool resetClearsEffects{true};
  bool resetClearsQueueIndices{true};
  bool panicGenerationsObservable{true};
  bool programChangePreservesNrpnValues{true};
  bool sampleAccurateResetBoundary{true};
  bool gm1QuietIntervalEnforced{true};
  bool guardedSysexIgnoredBoundary{true};
  bool boundaryPlanningTransactional{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return resetReinitializesParts && resetClearsVoiceMembership &&
           resetClearsEffects && resetClearsQueueIndices &&
           panicGenerationsObservable && programChangePreservesNrpnValues &&
           sampleAccurateResetBoundary && gm1QuietIntervalEnforced &&
           guardedSysexIgnoredBoundary && boundaryPlanningTransactional;
  }
};

// Sample-time clock for the documented GM1 System-On quiet interval. The
// reducer stores the guard in integer milliseconds; this adapter clock keeps
// the fractional sample remainder so short audio blocks cannot make the
// 50 ms interval drift or expire early.
struct Vsc32ResetGuardClockContract {
  bool sampleTimeDriven{true};
  bool fractionalRemainderPreserved{true};
  bool eventBoundaryDriven{true};
  bool sourcePortValidated{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return sampleTimeDriven && fractionalRemainderPreserved &&
           eventBoundaryDriven && sourcePortValidated &&
           allocationFree;
  }
};

class Vsc32ResetGuardClock final {
public:
  [[nodiscard]] bool setSampleRate(const Vsc32SampleRate rate) noexcept {
    const auto value = static_cast<std::uint32_t>(rate);
    if (!Vsc32AudioSinkContract::supportsSampleRate(value)) return false;
    sampleRate_ = value;
    remainder_ = 0U;
    return true;
  }

  [[nodiscard]] std::uint32_t advanceFrames(
      const std::uint32_t frames) noexcept {
    const auto elapsed = remainder_ +
        static_cast<std::uint64_t>(frames) * 1000ULL;
    const auto milliseconds = elapsed / sampleRate_;
    remainder_ = elapsed % sampleRate_;
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(
        milliseconds, std::numeric_limits<std::uint32_t>::max()));
  }

  void reset() noexcept { remainder_ = 0U; }

  [[nodiscard]] std::uint32_t sampleRate() const noexcept { return sampleRate_; }
  [[nodiscard]] std::uint64_t remainder() const noexcept { return remainder_; }

private:
  std::uint32_t sampleRate_{22'050U};
  std::uint64_t remainder_{};
};

enum class Vsc32RendererParityStatus : std::uint8_t {
  unproven,
  partial,
  proven,
};

// Single ADEL-owned ledger for parity claims that still require owner-backed
// evidence.  Keeping these negative facts typed makes it impossible for a
// fixture or descriptor to imply strict recreation readiness merely because
// the surrounding state projection is complete.
struct Vsc32ParityGapContract {
  static constexpr std::uint8_t requiredEvidenceCount = 7;

  bool ownerEnvelopeCurveProven{false};
  bool ownerInterpolationProven{false};
  bool sysexRendererJoinProven{false};
  bool drumRendererJoinProven{false};
  bool guestPcmOracleAvailable{false};
  bool adaptiveCpuResponseLawProven{false};
  bool ownerDspEquationParityProven{false};
  bool unsupportedPathsReported{true};
  bool evidenceReceiptBound{false};
  // Opaque, nonzero identity of the evidence receipt.  The receipt payload
  // remains external; this fingerprint prevents a bare boolean from claiming
  // that evidence was bound when no concrete receipt can be identified.
  std::uint64_t evidenceReceiptFingerprint{};
  bool strictParityAccepted{false};

  [[nodiscard]] constexpr std::uint8_t provenEvidenceCount() const noexcept {
    return static_cast<std::uint8_t>(ownerEnvelopeCurveProven) +
        static_cast<std::uint8_t>(ownerInterpolationProven) +
        static_cast<std::uint8_t>(sysexRendererJoinProven) +
        static_cast<std::uint8_t>(drumRendererJoinProven) +
        static_cast<std::uint8_t>(guestPcmOracleAvailable) +
        static_cast<std::uint8_t>(adaptiveCpuResponseLawProven) +
        static_cast<std::uint8_t>(ownerDspEquationParityProven);
  }

  [[nodiscard]] constexpr bool allRequiredEvidenceProven() const noexcept {
    return provenEvidenceCount() == requiredEvidenceCount;
  }

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto anyProven = ownerEnvelopeCurveProven ||
        ownerInterpolationProven || sysexRendererJoinProven ||
        drumRendererJoinProven || guestPcmOracleAvailable ||
        adaptiveCpuResponseLawProven || ownerDspEquationParityProven;
    const auto receiptBindingConsistent =
        evidenceReceiptBound == (evidenceReceiptFingerprint != 0U);
    return unsupportedPathsReported && receiptBindingConsistent &&
           (!anyProven || evidenceReceiptBound) &&
           (!strictParityAccepted ||
            (evidenceReceiptBound && allRequiredEvidenceProven()));
  }

  // Strict recreation readiness is a stronger promotion gate than structural
  // validity: every tracked parity claim must be proven by one bound receipt,
  // and acceptance must be explicit. Partial evidence stays usable for
  // diagnostics without being mistaken for a complete parity claim.
  [[nodiscard]] constexpr bool strictReadinessReady() const noexcept {
    return valid() && evidenceReceiptBound && strictParityAccepted &&
        allRequiredEvidenceProven();
  }

  [[nodiscard]] constexpr bool bindsReceipt(
      const Vsc32VerificationReceipt& receipt) const noexcept {
    return valid() && receipt.valid() && evidenceReceiptBound &&
        evidenceReceiptFingerprint != 0U &&
        evidenceReceiptFingerprint == receipt.evidenceFingerprint();
  }

  [[nodiscard]] constexpr bool strictReadinessReady(
      const Vsc32VerificationReceipt& receipt) const noexcept {
    return strictReadinessReady() && receipt.guestPcmSource &&
        bindsReceipt(receipt);
  }
};

// Percussion is present in the VSC catalog and reducer state, but the current
// audible alpha has no owner-backed drum-note resolver. Keep the unsupported
// renderer path explicit until a native drum projection is proven.
struct Vsc32DrumPlaybackContract {
  static constexpr std::uint8_t keyCount = 128;
  static constexpr std::uint8_t maximumDocumentedSets = 26;

  bool catalogSelection{true};
  bool reducerOverrideState{true};
  bool pointerFreeKeyProjection{true};
  // The typed value-only voice handoff is implemented even though the
  // owner-backed audible drum renderer remains unavailable.
  bool valueVoiceProjection{true};
  bool rendererVoiceProjection{false};
  bool unsupportedReported{true};
  Vsc32RendererParityStatus parityStatus{Vsc32RendererParityStatus::partial};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return catalogSelection && reducerOverrideState && pointerFreeKeyProjection &&
           valueVoiceProjection &&
           !rendererVoiceProjection && unsupportedReported &&
           maximumDocumentedSets == 26 &&
           parityStatus != Vsc32RendererParityStatus::proven;
  }
};

// Value-only drum voice preparation.  This consumes the recovered 128-key
// override projection and attack velocity while leaving immutable waveform and
// catalog resolution on the prepared-model side.
struct Vsc32DrumVoiceJoinContract {
  bool keyProjectionConsumed{true};
  bool velocityGainApplied{true};
  bool coarsePitchConvertedToCents{true};
  bool sendsNormalizedBy127{true};
  bool assignGroupPreserved{true};
  bool panForwarded{true};
  bool ownerWaveformExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return keyProjectionConsumed && velocityGainApplied &&
           coarsePitchConvertedToCents && sendsNormalizedBy127 &&
           assignGroupPreserved && panForwarded && ownerWaveformExternal &&
           allocationFree;
  }
};

// Pointer-free value passed from the ADEL MIDI reducer toward a VSC32 voice
// renderer. It contains resolved part state only; owner pointers, wave
// handles, and renderer objects remain on the prepared-model side.
inline constexpr std::array<MidiReceiveMask, 20U> vsc32ReceiveMaskTable{{
    MidiReceiveMask::notes,
    MidiReceiveMask::programChange,
    MidiReceiveMask::bankSelect,
    MidiReceiveMask::bankSelectLsb,
    MidiReceiveMask::controlChange,
    MidiReceiveMask::pitchBend,
    MidiReceiveMask::channelPressure,
    MidiReceiveMask::modulation,
    MidiReceiveMask::volume,
    MidiReceiveMask::pan,
    MidiReceiveMask::expression,
    MidiReceiveMask::holdPedal,
    MidiReceiveMask::sostenuto,
    MidiReceiveMask::portamento,
    MidiReceiveMask::portamentoControl,
    MidiReceiveMask::effectSends,
    MidiReceiveMask::rpn,
    MidiReceiveMask::nrpn,
    MidiReceiveMask::dataEntry,
    MidiReceiveMask::channelMode,
}};

[[nodiscard]] constexpr bool vsc32ReceiveMaskTableCanonical() noexcept {
  if (vsc32ReceiveMaskTable.size() != 20U) return false;
  for (std::size_t index = 0U; index < vsc32ReceiveMaskTable.size(); ++index)
    if (static_cast<std::uint8_t>(vsc32ReceiveMaskTable[index]) != index)
      return false;
  return true;
}

static_assert(vsc32ReceiveMaskTableCanonical());

struct Vsc32PartRenderProjection {
  static constexpr std::uint32_t receiveMaskBitCount =
      static_cast<std::uint32_t>(vsc32ReceiveMaskTable.size());
  static constexpr std::uint32_t receiveMaskValidBits =
      (std::uint32_t{1} << receiveMaskBitCount) - 1U;

  GsToneSelection tone{};
  // Bank Select is latched independently until Program Change. Preserve the
  // pending pair alongside the active tone so a renderer cannot mistake a
  // pre-program bank write for an already-resolved patch.
  std::uint8_t pendingBankMsb{};
  std::uint8_t pendingBankLsb{};
  // The input MIDI channel and the GS part's receive channel are distinct:
  // GS routing may join a source channel to another part. Preserve both at
  // the value boundary so a renderer cannot silently assume identity.
  std::uint8_t receiveChannel{};
  bool drumPart{};
  std::uint8_t rhythmMap{};
  // GS assign mode is a per-part allocation policy (0=single, 1=limited
  // multi, 2=full multi). Preserve it as a value-only input; native voice
  // allocation may consume it without consulting reducer storage.
  GsAssignMode assignMode{GsAssignMode::limitedMulti};
  std::uint8_t modulation{};
  std::uint8_t channelPressure{};
  std::uint8_t volume{100};
  std::uint8_t pan{64};
  std::uint8_t expression{127};
  std::uint8_t portamentoTime{};
  std::uint8_t portamentoControl{};
  std::uint8_t reverbSend{40};
  std::uint8_t chorusSend{};
  std::uint8_t delaySend{};
  bool holdPedal{};
  bool sostenutoPedal{};
  bool portamento{};
  bool softPedal{};
  MidiChannelMode channelMode{MidiChannelMode::poly};
  std::uint8_t channelModeValue{};
  bool localControl{true};
  std::uint64_t allSoundOffGeneration{};
  std::uint64_t allNotesOffGeneration{};
  std::uint16_t pitchBend{8192};
  std::uint8_t pitchBendSensitivity{2};
  std::uint16_t masterFineTune{8192};
  std::uint8_t masterCoarseTune{64};
  GsParameterSelect parameterSelect{GsParameterSelect::none};
  std::uint8_t rpnMsb{127};
  std::uint8_t rpnLsb{127};
  std::uint8_t nrpnMsb{127};
  std::uint8_t nrpnLsb{127};
  std::uint8_t dataEntryMsb{};
  std::uint8_t dataEntryLsb{};
  std::uint8_t keyShift{64};
  std::uint8_t velocitySenseDepth{64};
  std::uint8_t velocitySenseOffset{64};
  std::uint8_t keyboardRangeLow{};
  std::uint8_t keyboardRangeHigh{127};
  std::uint8_t cc1Controller{16};
  std::uint8_t cc2Controller{17};
  std::array<std::uint8_t, 8> toneModify{64, 64, 64, 64, 64, 64, 64, 64};
  GsToneMap toneMapNumber{GsToneMap::selected};
  GsToneMap selectedToneMap{GsToneMap::sc88};
  std::array<std::uint8_t, 12> scaleTuning{64, 64, 64, 64, 64, 64,
                                            64, 64, 64, 64, 64, 64};
  // Lossless snapshots of the overlapping opaque GS part tables. The masks
  // distinguish an unwritten zero from an explicit zero on the wire.
  std::array<std::uint8_t, Vsc32PartFlagBlockContract::byteCount>
      flagBlockRaw{};
  std::uint16_t flagBlockWrittenMask{};
  std::array<std::uint8_t, Vsc32VoiceReserveContract::byteCount>
      voiceReserveRaw{};
  std::uint16_t voiceReserveWrittenMask{};
  // Bit n corresponds to MidiReceiveMask's stable enum ordinal. A packed
  // value keeps the realtime handoff pointer-free and avoids twenty ABI
  // dependent bool fields.
  std::uint32_t receiveMaskBits{receiveMaskValidBits};
  bool eqEnabled{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto toneMapValid = [](const GsToneMap map) noexcept {
      return static_cast<std::uint8_t>(map) <=
          static_cast<std::uint8_t>(GsToneMap::sc8820);
    };
    const auto maskedBytesValid = [](const auto& values,
                                     const std::uint16_t mask) noexcept {
      for (std::size_t index = 0U; index < values.size(); ++index)
        if ((mask & (std::uint16_t{1U} << index)) != 0U &&
            values[index] >= 128U)
          return false;
      return true;
    };
    return pitchBend <= 16383 && pitchBendSensitivity <= 127 &&
           receiveChannel <= midiReceiveChannelOff &&
           masterFineTune <= 16383 && rhythmMap <= 2 &&
           static_cast<std::uint8_t>(assignMode) <=
               static_cast<std::uint8_t>(GsAssignMode::fullMulti) &&
           static_cast<std::uint8_t>(parameterSelect) <=
               static_cast<std::uint8_t>(GsParameterSelect::nrpn) &&
           rpnMsb < 128U && rpnLsb < 128U && nrpnMsb < 128U &&
           nrpnLsb < 128U && dataEntryMsb < 128U && dataEntryLsb < 128U &&
           pendingBankMsb < 128U && pendingBankLsb < 128U &&
           drumPart == (rhythmMap != 0) && tone.bankMsb < 128 &&
           tone.bankLsb < 128 && tone.program < 128 &&
           toneMapValid(tone.resolvedMap) &&
           keyboardRangeLow <= keyboardRangeHigh &&
           keyboardRangeHigh < 128 && cc1Controller < 128 &&
           cc2Controller < 128 && toneMapValid(toneMapNumber) &&
           toneMapValid(selectedToneMap) &&
           static_cast<std::uint8_t>(channelMode) >=
               static_cast<std::uint8_t>(MidiChannelMode::omniOff) &&
           static_cast<std::uint8_t>(channelMode) <=
               static_cast<std::uint8_t>(MidiChannelMode::poly) &&
           midiChannelModeValueValid(channelMode, channelModeValue) &&
           (receiveMaskBits & ~receiveMaskValidBits) == 0U &&
           maskedBytesValid(flagBlockRaw, flagBlockWrittenMask) &&
           maskedBytesValid(voiceReserveRaw, voiceReserveWrittenMask);
  }

  friend bool operator==(const Vsc32PartRenderProjection&,
                         const Vsc32PartRenderProjection&) = default;
};

static_assert(
    static_cast<std::uint8_t>(MidiReceiveMask::channelMode) + 1U ==
    Vsc32PartRenderProjection::receiveMaskBitCount,
    "VSC32 receive-mask projection must cover every MIDI mask enumerator");

[[nodiscard]] inline bool vsc32ReceiveMaskEnabled(
    const MidiChannelState& part, const MidiReceiveMask mask) noexcept {
  switch (mask) {
    case MidiReceiveMask::notes: return part.receiveNotes;
    case MidiReceiveMask::programChange: return part.receiveProgramChange;
    case MidiReceiveMask::bankSelect: return part.receiveBankSelect;
    case MidiReceiveMask::bankSelectLsb: return part.receiveBankSelectLsb;
    case MidiReceiveMask::controlChange: return part.receiveControlChange;
    case MidiReceiveMask::pitchBend: return part.receivePitchBend;
    case MidiReceiveMask::channelPressure: return part.receiveChannelPressure;
    case MidiReceiveMask::modulation: return part.receiveModulation;
    case MidiReceiveMask::volume: return part.receiveVolume;
    case MidiReceiveMask::pan: return part.receivePan;
    case MidiReceiveMask::expression: return part.receiveExpression;
    case MidiReceiveMask::holdPedal: return part.receiveHoldPedal;
    case MidiReceiveMask::sostenuto: return part.receiveSostenuto;
    case MidiReceiveMask::portamento: return part.receivePortamento;
    case MidiReceiveMask::portamentoControl:
      return part.receivePortamentoControl;
    case MidiReceiveMask::effectSends: return part.receiveEffectSends;
    case MidiReceiveMask::rpn: return part.receiveRpn;
    case MidiReceiveMask::nrpn: return part.receiveNrpn;
    case MidiReceiveMask::dataEntry: return part.receiveDataEntry;
    case MidiReceiveMask::channelMode: return part.receiveChannelMode;
  }
  return false;
}

[[nodiscard]] inline Vsc32PartRenderProjection captureVsc32PartProjection(
    const MidiChannelState& part) noexcept {
  Vsc32PartRenderProjection result;
  result.tone = part.tone;
  result.pendingBankMsb = part.bankMsb;
  result.pendingBankLsb = part.bankLsb;
  result.receiveChannel = part.receiveChannel;
  result.drumPart = part.drumPart();
  result.rhythmMap = part.rhythmMap;
  result.assignMode = part.assignMode;
  result.modulation = part.modulation;
  result.channelPressure = part.channelPressure;
  result.volume = part.volume;
  result.pan = part.pan;
  result.expression = part.expression;
  result.portamentoTime = part.portamentoTime;
  result.portamentoControl = part.portamentoControl;
  result.reverbSend = part.reverbSend;
  result.chorusSend = part.chorusSend;
  result.delaySend = part.delaySend;
  result.holdPedal = part.holdPedal;
  result.sostenutoPedal = part.sostenutoPedal;
  result.portamento = part.portamento;
  result.softPedal = part.softPedal;
  result.channelMode = part.channelMode;
  result.channelModeValue = part.channelModeValue;
  result.localControl = part.localControl;
  result.allSoundOffGeneration = part.allSoundOffGeneration;
  result.allNotesOffGeneration = part.allNotesOffGeneration;
  result.pitchBend = part.pitchBend;
  result.pitchBendSensitivity = part.pitchBendSensitivity;
  result.masterFineTune = part.masterFineTune;
  result.masterCoarseTune = part.masterCoarseTune;
  result.parameterSelect = part.parameterSelect;
  result.rpnMsb = part.rpnMsb;
  result.rpnLsb = part.rpnLsb;
  result.nrpnMsb = part.nrpnMsb;
  result.nrpnLsb = part.nrpnLsb;
  result.dataEntryMsb = part.dataEntryMsb;
  result.dataEntryLsb = part.dataEntryLsb;
  result.keyShift = part.keyShift;
  result.velocitySenseDepth = part.velocitySenseDepth;
  result.velocitySenseOffset = part.velocitySenseOffset;
  result.keyboardRangeLow = part.keyboardRangeLow;
  result.keyboardRangeHigh = part.keyboardRangeHigh;
  result.cc1Controller = part.cc1Controller;
  result.cc2Controller = part.cc2Controller;
  result.toneModify = part.toneModify;
  result.toneMapNumber = part.toneMapNumber;
  result.selectedToneMap = part.selectedToneMap;
  result.scaleTuning = part.scaleTuning;
  result.flagBlockRaw = part.flagBlockRaw;
  result.flagBlockWrittenMask = part.flagBlockWrittenMask;
  result.voiceReserveRaw = part.voiceReserveRaw;
  result.voiceReserveWrittenMask = part.voiceReserveWrittenMask;
  result.receiveMaskBits = 0U;
  for (const auto mask : vsc32ReceiveMaskTable)
    if (vsc32ReceiveMaskEnabled(part, mask))
      result.receiveMaskBits |=
          std::uint32_t{1} << static_cast<std::uint8_t>(mask);
  result.eqEnabled = part.eqEnabled;
  return result;
}

// Renderer-ready scalar controls.  This frame is intentionally value-only:
// no owner handles, waveform pointers, or mutable reducer references cross
// the ADEL boundary.  Native voice code can consume it directly at an event
// boundary while its private DSP equations remain independently versioned.
struct Vsc32RendererControlFrame {
  std::uint8_t port{};
  std::uint8_t channel{};
  std::uint8_t receiveChannel{};
  float volumeGain{};
  float expressionGain{1.0F};
  float panPosition{0.5F};
  float reverbSend{};
  float chorusSend{};
  float delaySend{};
  std::uint8_t modulation{};
  std::uint8_t channelPressure{};
  std::uint8_t portamentoTime{};
  std::uint8_t portamentoControl{};
  std::uint16_t pitchBend{8192};
  std::uint8_t pitchBendSensitivity{2};
  // RPN tuning values remain raw protocol-domain values at this boundary.
  // Their owner-specific cent/semitone conversion is intentionally separate.
  std::uint16_t masterFineTune{8192};
  std::uint8_t masterCoarseTune{64};
  GsParameterSelect parameterSelect{GsParameterSelect::none};
  std::uint8_t rpnMsb{127};
  std::uint8_t rpnLsb{127};
  std::uint8_t nrpnMsb{127};
  std::uint8_t nrpnLsb{127};
  std::uint8_t dataEntryMsb{};
  std::uint8_t dataEntryLsb{};
  bool holdPedal{};
  bool sostenutoPedal{};
  bool portamento{};
  bool softPedal{};
  MidiChannelMode channelMode{MidiChannelMode::poly};
  std::uint8_t channelModeValue{};
  bool localControl{true};
  std::uint64_t allSoundOffGeneration{};
  std::uint64_t allNotesOffGeneration{};
  bool drumPart{};
  GsToneSelection tone{};
  std::uint8_t pendingBankMsb{};
  std::uint8_t pendingBankLsb{};
  std::uint8_t rhythmMap{};
  GsAssignMode assignMode{GsAssignMode::limitedMulti};
  std::uint8_t keyShift{64};
  std::uint8_t velocitySenseDepth{64};
  std::uint8_t velocitySenseOffset{64};
  std::uint8_t keyboardRangeLow{};
  std::uint8_t keyboardRangeHigh{127};
  std::uint8_t cc1Controller{16};
  std::uint8_t cc2Controller{17};
  GsToneMap toneMapNumber{GsToneMap::selected};
  GsToneMap selectedToneMap{GsToneMap::sc88};
  std::array<std::uint8_t, 12> scaleTuning{64, 64, 64, 64, 64, 64,
                                            64, 64, 64, 64, 64, 64};
  std::array<std::uint8_t, 8> toneModify{64, 64, 64, 64, 64, 64, 64, 64};
  std::uint32_t receiveMaskBits{
      Vsc32PartRenderProjection::receiveMaskValidBits};
  bool eqEnabled{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return port < midiPortCount && channel < midiChannelCount &&
           receiveChannel <= midiReceiveChannelOff &&
           vsc32FiniteFloat(volumeGain) && volumeGain >= 0.0F &&
           volumeGain <= 1.0F && vsc32FiniteFloat(expressionGain) &&
           expressionGain >= 0.0F && expressionGain <= 1.0F &&
           vsc32FiniteFloat(panPosition) && panPosition >= 0.0F &&
           panPosition <= 1.0F && vsc32FiniteFloat(reverbSend) &&
           reverbSend >= 0.0F && reverbSend <= 1.0F &&
           vsc32FiniteFloat(chorusSend) && chorusSend >= 0.0F &&
           chorusSend <= 1.0F && vsc32FiniteFloat(delaySend) &&
           delaySend >= 0.0F && delaySend <= 1.0F && pitchBend <= 16383 &&
           pitchBendSensitivity <= 127 && masterFineTune <= 16383 &&
           masterCoarseTune <= 127 &&
           static_cast<std::uint8_t>(parameterSelect) <=
               static_cast<std::uint8_t>(GsParameterSelect::nrpn) &&
           rpnMsb < 128U && rpnLsb < 128U && nrpnMsb < 128U &&
           nrpnLsb < 128U && dataEntryMsb < 128U && dataEntryLsb < 128U &&
           static_cast<std::uint8_t>(channelMode) >=
               static_cast<std::uint8_t>(MidiChannelMode::omniOff) &&
           static_cast<std::uint8_t>(channelMode) <=
               static_cast<std::uint8_t>(MidiChannelMode::poly) &&
           midiChannelModeValueValid(channelMode, channelModeValue) &&
           (receiveMaskBits & ~Vsc32PartRenderProjection::receiveMaskValidBits) ==
               0U && rhythmMap <= gsDrumMapCount &&
           static_cast<std::uint8_t>(assignMode) <=
               static_cast<std::uint8_t>(GsAssignMode::fullMulti) &&
           pendingBankMsb < 128U && pendingBankLsb < 128U &&
           drumPart == (rhythmMap != 0U) &&
           keyboardRangeLow <= keyboardRangeHigh && keyboardRangeHigh < 128U &&
           cc1Controller < 128U && cc2Controller < 128U &&
           static_cast<std::uint8_t>(toneMapNumber) <=
               static_cast<std::uint8_t>(GsToneMap::sc8820) &&
           static_cast<std::uint8_t>(selectedToneMap) <=
               static_cast<std::uint8_t>(GsToneMap::sc8820) &&
           tone.bankMsb < 128U && tone.bankLsb < 128U &&
           tone.program < 128U &&
           static_cast<std::uint8_t>(tone.resolvedMap) <=
               static_cast<std::uint8_t>(GsToneMap::sc8820) &&
           std::all_of(scaleTuning.begin(), scaleTuning.end(),
                       [](const std::uint8_t value) { return value <= 127U; }) &&
           std::all_of(toneModify.begin(), toneModify.end(),
                       [](const std::uint8_t value) { return value <= 127U; });
  }
};

[[nodiscard]] inline Vsc32RendererControlFrame captureVsc32RendererControlFrame(
    const Vsc32PartRenderProjection& projection,
    const std::size_t channel,
    const std::size_t port = 0U) noexcept {
  Vsc32RendererControlFrame result;
  if (port >= midiPortCount || channel >= midiChannelCount ||
      !projection.valid())
    return result;
  const auto normalize = [](const std::uint8_t value) constexpr noexcept {
    return static_cast<float>(value) / 127.0F;
  };
  result.port = static_cast<std::uint8_t>(port);
  result.channel = static_cast<std::uint8_t>(channel);
  result.receiveChannel = projection.receiveChannel;
  result.volumeGain = normalize(projection.volume);
  result.expressionGain = normalize(projection.expression);
  result.panPosition = normalize(projection.pan);
  result.reverbSend = normalize(projection.reverbSend);
  result.chorusSend = normalize(projection.chorusSend);
  result.delaySend = normalize(projection.delaySend);
  result.modulation = projection.modulation;
  result.channelPressure = projection.channelPressure;
  result.portamentoTime = projection.portamentoTime;
  result.portamentoControl = projection.portamentoControl;
  result.pitchBend = projection.pitchBend;
  result.pitchBendSensitivity = projection.pitchBendSensitivity;
  result.masterFineTune = projection.masterFineTune;
  result.masterCoarseTune = projection.masterCoarseTune;
  result.parameterSelect = projection.parameterSelect;
  result.rpnMsb = projection.rpnMsb;
  result.rpnLsb = projection.rpnLsb;
  result.nrpnMsb = projection.nrpnMsb;
  result.nrpnLsb = projection.nrpnLsb;
  result.dataEntryMsb = projection.dataEntryMsb;
  result.dataEntryLsb = projection.dataEntryLsb;
  result.holdPedal = projection.holdPedal;
  result.sostenutoPedal = projection.sostenutoPedal;
  result.portamento = projection.portamento;
  result.softPedal = projection.softPedal;
  result.channelMode = projection.channelMode;
  result.channelModeValue = projection.channelModeValue;
  result.localControl = projection.localControl;
  result.allSoundOffGeneration = projection.allSoundOffGeneration;
  result.allNotesOffGeneration = projection.allNotesOffGeneration;
  result.drumPart = projection.drumPart;
  result.tone = projection.tone;
  result.pendingBankMsb = projection.pendingBankMsb;
  result.pendingBankLsb = projection.pendingBankLsb;
  result.rhythmMap = projection.rhythmMap;
  result.assignMode = projection.assignMode;
  result.keyShift = projection.keyShift;
  result.velocitySenseDepth = projection.velocitySenseDepth;
  result.velocitySenseOffset = projection.velocitySenseOffset;
  result.keyboardRangeLow = projection.keyboardRangeLow;
  result.keyboardRangeHigh = projection.keyboardRangeHigh;
  result.cc1Controller = projection.cc1Controller;
  result.cc2Controller = projection.cc2Controller;
  result.toneMapNumber = projection.toneMapNumber;
  result.selectedToneMap = projection.selectedToneMap;
  result.scaleTuning = projection.scaleTuning;
  result.toneModify = projection.toneModify;
  result.receiveMaskBits = projection.receiveMaskBits;
  result.eqEnabled = projection.eqEnabled;
  return result;
}

// Parameter-selector state is protocol context, not an owner DSP equation.
// Preserve the reducer's RPN/NRPN latches and data-entry bytes so a native
// consumer can make the same selection without reaching back into GsDeviceState.
struct Vsc32ParameterSelectorJoinContract {
  bool selectorForwarded{true};
  bool rpnBytesForwarded{true};
  bool nrpnBytesForwarded{true};
  bool dataEntryForwarded{true};
  bool dataEntry14BitPacked{true};
  bool nrpnDataEntryLsbIgnored{true};
  bool nullSelectorsRepresented{true};
  bool receiveGatePreserved{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return selectorForwarded && rpnBytesForwarded && nrpnBytesForwarded &&
           dataEntryForwarded && dataEntry14BitPacked &&
           nrpnDataEntryLsbIgnored && nullSelectorsRepresented &&
           receiveGatePreserved && allocationFree;
  }
};

struct Vsc32ParameterSelectorFrame {
  std::uint8_t port{};
  std::uint8_t channel{};
  GsParameterSelect selected{GsParameterSelect::none};
  std::uint8_t rpnMsb{127};
  std::uint8_t rpnLsb{127};
  std::uint8_t nrpnMsb{127};
  std::uint8_t nrpnLsb{127};
  std::uint8_t dataEntryMsb{};
  std::uint8_t dataEntryLsb{};
  std::uint16_t dataEntryPacked14{};
  bool dataEntryLsbIgnored{};
  bool accepted{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return port < midiPortCount && channel < midiChannelCount &&
           static_cast<std::uint8_t>(selected) <=
               static_cast<std::uint8_t>(GsParameterSelect::nrpn) &&
           rpnMsb < 128U && rpnLsb < 128U && nrpnMsb < 128U &&
           nrpnLsb < 128U && dataEntryMsb < 128U && dataEntryLsb < 128U &&
           dataEntryPacked14 <= 16383U &&
           dataEntryLsbIgnored == (selected == GsParameterSelect::nrpn);
  }

  [[nodiscard]] constexpr bool rpnNull() const noexcept {
    return rpnMsb == 127U && rpnLsb == 127U;
  }

  [[nodiscard]] constexpr bool nrpnNull() const noexcept {
    return nrpnMsb == 127U && nrpnLsb == 127U;
  }
};

class Vsc32ParameterSelectorJoin final {
public:
  [[nodiscard]] static Vsc32ParameterSelectorFrame resolve(
      const Vsc32RendererControlFrame& controls) noexcept {
    Vsc32ParameterSelectorFrame result;
    if (!controls.valid()) return result;
    result.port = controls.port;
    result.channel = controls.channel;
    result.selected = controls.parameterSelect;
    result.rpnMsb = controls.rpnMsb;
    result.rpnLsb = controls.rpnLsb;
    result.nrpnMsb = controls.nrpnMsb;
    result.nrpnLsb = controls.nrpnLsb;
    result.dataEntryMsb = controls.dataEntryMsb;
    result.dataEntryLsb = controls.dataEntryLsb;
    result.dataEntryPacked14 = static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(result.dataEntryMsb) << 7U) |
        result.dataEntryLsb);
    result.dataEntryLsbIgnored = result.selected == GsParameterSelect::nrpn;
    const auto mask = result.selected == GsParameterSelect::rpn
        ? MidiReceiveMask::rpn
        : result.selected == GsParameterSelect::nrpn
            ? MidiReceiveMask::nrpn
            : MidiReceiveMask::controlChange;
    result.accepted = (controls.receiveMaskBits &
                       (std::uint32_t{1} << static_cast<std::uint8_t>(mask))) !=
        0U;
    return result;
  }
};

inline Vsc32RpnTuningFrame Vsc32RpnTuningJoin::resolve(
    const Vsc32RendererControlFrame& controls) noexcept {
  Vsc32RpnTuningFrame result;
  if (!controls.valid()) return result;
  result.port = controls.port;
  result.channel = controls.channel;
  result.pitchBendSensitivity = controls.pitchBendSensitivity;
  result.fineTune = controls.masterFineTune;
  result.coarseTune = controls.masterCoarseTune;
  result.fineTuneDelta = static_cast<std::int16_t>(
      static_cast<int>(result.fineTune) -
      static_cast<int>(Vsc32RpnTuningJoinContract::fineTuneCentre));
  result.coarseTuneDelta = static_cast<std::int8_t>(
      static_cast<int>(result.coarseTune) -
      static_cast<int>(Vsc32RpnTuningJoinContract::coarseTuneCentre));
  result.accepted = (controls.receiveMaskBits &
                     (std::uint32_t{1} << static_cast<std::uint8_t>(
                         MidiReceiveMask::rpn))) != 0U;
  return result;
}

struct Vsc32ModulationFrame {
  std::uint8_t port{};
  std::uint8_t channel{};
  float wheel{};
  float channelPressure{};
  float vibratoRate{};
  float vibratoDepth{};
  float vibratoDelay{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return port < midiPortCount && channel < midiChannelCount &&
           wheel >= 0.0F && wheel <= 1.0F && channelPressure >= 0.0F &&
           channelPressure <= 1.0F && vibratoRate >= 0.0F &&
           vibratoRate <= 1.0F && vibratoDepth >= 0.0F &&
           vibratoDepth <= 1.0F && vibratoDelay >= 0.0F &&
           vibratoDelay <= 1.0F;
  }
};

[[nodiscard]] inline Vsc32ModulationFrame captureVsc32ModulationFrame(
    const Vsc32RendererControlFrame& controls) noexcept {
  Vsc32ModulationFrame result;
  if (!controls.valid()) return result;
  const auto normalize = [](const std::uint8_t value) constexpr noexcept {
    return static_cast<float>(value) / 127.0F;
  };
  result.port = controls.port;
  result.channel = controls.channel;
  result.wheel = normalize(controls.modulation);
  result.channelPressure = normalize(controls.channelPressure);
  result.vibratoRate = normalize(controls.toneModify[0]);
  result.vibratoDepth = normalize(controls.toneModify[1]);
  result.vibratoDelay = normalize(controls.toneModify[7]);
  return result;
}

// Renderer-facing modulation projection. The reducer-normalized wheel and
// channel-pressure values are paired with the three NRPN vibrato lanes and
// explicit receive gates before entering a voice request. This remains a
// value-only handoff: the owner's LFO waveform/equation and pressure response
// stay outside the contract.
struct Vsc32ModulationRenderJoinContract {
  bool wheelGateApplied{true};
  bool channelPressureGateApplied{true};
  bool vibratoGateApplied{true};
  bool normalizedValuesForwarded{true};
  bool ownerEquationExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return wheelGateApplied && channelPressureGateApplied &&
           vibratoGateApplied && normalizedValuesForwarded &&
           ownerEquationExternal && allocationFree;
  }
};

struct Vsc32ModulationRenderFrame {
  Vsc32ModulationFrame values{};
  bool wheelAccepted{};
  bool channelPressureAccepted{};
  bool vibratoAccepted{};

  [[nodiscard]] bool valid() const noexcept {
    return values.valid();
  }
};

class Vsc32ModulationRenderJoin final {
public:
  [[nodiscard]] static Vsc32ModulationRenderFrame resolve(
      const Vsc32RendererControlFrame& controls) noexcept {
    Vsc32ModulationRenderFrame result;
    if (!controls.valid()) return result;
    result.values = captureVsc32ModulationFrame(controls);
    const auto enabled = [&controls](const MidiReceiveMask mask) noexcept {
      return (controls.receiveMaskBits &
              (std::uint32_t{1} << static_cast<std::uint8_t>(mask))) != 0U;
    };
    result.wheelAccepted = enabled(MidiReceiveMask::modulation);
    result.channelPressureAccepted =
        enabled(MidiReceiveMask::channelPressure);
    result.vibratoAccepted = enabled(MidiReceiveMask::nrpn);
    return result;
  }
};

// Tone-modify NRPN values are stored by the reducer as eight 7-bit controls
// centred at 64.  This join forwards the raw bytes and exposes their signed
// centre-relative deltas without guessing whether an owner field is a rate,
// depth, cutoff, or envelope-time unit.
struct Vsc32ToneModifyJoinContract {
  static constexpr std::size_t fieldCount = 8U;
  static constexpr std::uint8_t centre = 64U;
  bool allFieldsForwarded{true};
  bool signedCentreRelativeDelta{true};
  bool modulationFieldsPreserved{true};
  bool allocationFree{true};
  bool ownerUnitsExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return fieldCount == 8U && centre == 64U && allFieldsForwarded &&
           signedCentreRelativeDelta && modulationFieldsPreserved &&
           allocationFree && ownerUnitsExternal;
  }
};

struct Vsc32ToneModifyFrame {
  std::uint8_t port{};
  std::uint8_t channel{};
  std::array<std::uint8_t, Vsc32ToneModifyJoinContract::fieldCount> raw{
      64U, 64U, 64U, 64U, 64U, 64U, 64U, 64U};
  std::array<std::int8_t, Vsc32ToneModifyJoinContract::fieldCount> relative{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return port < midiPortCount && channel < midiChannelCount &&
           std::all_of(raw.begin(), raw.end(), [](const std::uint8_t value) {
             return value < 128U;
           }) &&
           std::all_of(relative.begin(), relative.end(),
                       [](const std::int8_t value) {
                         return value >= -64 && value <= 63;
                       });
  }
};

class Vsc32ToneModifyJoin final {
public:
  [[nodiscard]] static Vsc32ToneModifyFrame resolve(
      const Vsc32RendererControlFrame& controls) noexcept {
    Vsc32ToneModifyFrame result;
    if (!controls.valid()) return result;
    result.port = controls.port;
    result.channel = controls.channel;
    result.raw = controls.toneModify;
    for (std::size_t index = 0U;
         index < Vsc32ToneModifyJoinContract::fieldCount; ++index) {
      result.relative[index] = static_cast<std::int8_t>(
          static_cast<int>(result.raw[index]) -
          static_cast<int>(Vsc32ToneModifyJoinContract::centre));
    }
    return result;
  }
};

// Renderer-facing NRPN projection. The eight relative tone-modify fields are
// joined with the part's NRPN receive gate before a voice request is emitted;
// owner cutoff, envelope, and vibrato unit conversions remain external.
struct Vsc32ToneModifyRenderJoinContract {
  bool fieldsForwarded{true};
  bool relativeDeltasPreserved{true};
  bool receiveGateApplied{true};
  bool ownerUnitsExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return fieldsForwarded && relativeDeltasPreserved && receiveGateApplied &&
           ownerUnitsExternal && allocationFree;
  }
};

struct Vsc32ToneModifyRenderFrame {
  Vsc32ToneModifyFrame values{};
  bool accepted{};

  [[nodiscard]] bool valid() const noexcept {
    return values.valid();
  }
};

class Vsc32ToneModifyRenderJoin final {
public:
  [[nodiscard]] static Vsc32ToneModifyRenderFrame resolve(
      const Vsc32RendererControlFrame& controls) noexcept {
    Vsc32ToneModifyRenderFrame result;
    if (!controls.valid()) return result;
    result.values = Vsc32ToneModifyJoin::resolve(controls);
    result.accepted = (controls.receiveMaskBits &
                       (std::uint32_t{1} << static_cast<std::uint8_t>(
                           MidiReceiveMask::nrpn))) != 0U;
    return result;
  }
};

struct Vsc32PortamentoRequest {
  std::uint8_t port{};
  std::uint8_t channel{};
  std::uint8_t previousNote{};
  std::uint8_t targetNote{};
  std::uint8_t timeControl{};
  std::uint8_t portamentoControl{};
  std::uint32_t durationSamples{};
  double startCents{};
  double targetCents{};
  bool enabled{};

  [[nodiscard]] bool valid() const noexcept {
    return port < midiPortCount && channel < midiChannelCount &&
           previousNote < 128U && targetNote < 128U && timeControl < 128U &&
           portamentoControl < 128U && std::isfinite(startCents) &&
           std::isfinite(targetCents) && targetCents == 0.0;
  }
};

[[nodiscard]] inline Vsc32PortamentoRequest makeVsc32PortamentoRequest(
    const Vsc32RendererControlFrame& controls,
    const std::uint8_t previousNote, const std::uint8_t targetNote,
    const std::uint32_t durationSamples) noexcept {
  Vsc32PortamentoRequest result;
  if (!controls.valid() || previousNote >= 128U || targetNote >= 128U)
    return result;
  result.port = controls.port;
  result.channel = controls.channel;
  result.previousNote = previousNote;
  result.targetNote = targetNote;
  result.timeControl = controls.portamentoTime;
  result.portamentoControl = controls.portamentoControl;
  result.durationSamples = durationSamples;
  result.startCents = controls.portamento
      ? static_cast<double>(static_cast<int>(targetNote) -
                            static_cast<int>(previousNote)) * 100.0
      : 0.0;
  result.targetCents = 0.0;
  result.enabled = controls.portamento && durationSamples != 0U;
  return result;
}

// Bounded native portamento state.  The recovered producer proves the start
// delta, zero target, and duration fields; this state machine uses a linear
// fallback interpolation until the owner's duration/interpolation tables are
// independently bound.
class Vsc32PortamentoState final {
public:
  [[nodiscard]] bool start(const Vsc32PortamentoRequest& request) noexcept {
    if (!request.valid()) return false;
    request_ = request;
    elapsedSamples_ = 0U;
    currentCents_ = request.enabled ? request.startCents : request.targetCents;
    active_ = request.enabled;
    return true;
  }

  [[nodiscard]] bool advance(const std::uint32_t samples) noexcept {
    if (!active_) return true;
    const auto duration = request_.durationSamples;
    if (duration == 0U) {
      currentCents_ = request_.targetCents;
      active_ = false;
      return true;
    }
    const auto remaining = duration -
        std::min<std::uint32_t>(elapsedSamples_, duration);
    const auto step = std::min(samples, remaining);
    elapsedSamples_ += step;
    const auto progress = static_cast<double>(elapsedSamples_) /
                          static_cast<double>(duration);
    currentCents_ = request_.startCents +
        (request_.targetCents - request_.startCents) * progress;
    if (elapsedSamples_ >= duration) {
      currentCents_ = request_.targetCents;
      active_ = false;
    }
    return std::isfinite(currentCents_);
  }

  [[nodiscard]] double currentCents() const noexcept { return currentCents_; }
  [[nodiscard]] bool active() const noexcept { return active_; }
  [[nodiscard]] const Vsc32PortamentoRequest& request() const noexcept {
    return request_;
  }

private:
  Vsc32PortamentoRequest request_{};
  std::uint32_t elapsedSamples_{};
  double currentCents_{};
  bool active_{};
};

// Renderer-facing portamento projection. The recovered start/target/duration
// tuple is paired with the part receive gate; the owner's duration table and
// interpolation curve remain outside this value-only boundary.
struct Vsc32PortamentoRenderJoinContract {
  bool startTargetForwarded{true};
  bool durationForwarded{true};
  bool receiveGateApplied{true};
  bool ownerInterpolationExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return startTargetForwarded && durationForwarded && receiveGateApplied &&
           ownerInterpolationExternal && allocationFree;
  }
};

struct Vsc32PortamentoRenderFrame {
  Vsc32PortamentoRequest request{};
  bool accepted{};

  [[nodiscard]] bool valid() const noexcept {
    return request.valid();
  }
};

class Vsc32PortamentoRenderJoin final {
public:
  [[nodiscard]] static Vsc32PortamentoRenderFrame resolve(
      const Vsc32RendererControlFrame& controls,
      const std::uint8_t previousNote, const std::uint8_t targetNote,
      const std::uint32_t durationSamples) noexcept {
    Vsc32PortamentoRenderFrame result;
    if (!controls.valid()) return result;
    result.request = makeVsc32PortamentoRequest(
        controls, previousNote, targetNote, durationSamples);
    result.accepted = result.request.valid() && controls.portamento &&
        (controls.receiveMaskBits &
         (std::uint32_t{1} << static_cast<std::uint8_t>(
             MidiReceiveMask::portamento))) != 0U;
    return result;
  }
};

struct Vsc32PitchJoinInput {
  double staticCents{};
  double partTermA{};
  double partTermB{};
  double globalTermA{};
  double globalTermB{};
  double pitchEnvelopeCents{};
  double portamentoCents{};
  double lfoOutput{};
  double lfoDepthCents{};
  std::uint16_t pitchBend{8192};
  std::uint8_t pitchBendSensitivity{2};
};

struct Vsc32PitchJoinResult {
  double sumCents{};
  double pitchBendCents{};
  double ratio{1.0};
  bool ratioClamped{};
  std::int32_t ownerTableIndex{};
  std::uint16_t ownerTableFraction{};
  std::int16_t ownerTableOctave{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && std::isfinite(sumCents) && std::isfinite(pitchBendCents) &&
           std::isfinite(ratio) && ratio > 0.0 && sumCents >= -9600.0 &&
           sumCents <= 9600.0 && ownerTableFraction < 12000U &&
           ownerTableOctave >= -8 && ownerTableOctave <= 8;
  }
};

// Native value-level pitch join.  This intentionally does not invent an LFO
// waveform or owner curve table: callers provide those prepared values, while
// the proven additive sum, bend sensitivity, clamp, and ratio conversion stay
// deterministic and allocation-free at the renderer boundary.
class Vsc32PitchJoin final {
public:
  [[nodiscard]] static Vsc32PitchJoinResult resolve(
      const Vsc32PitchJoinInput& input) noexcept {
    Vsc32PitchJoinResult result;
    if (input.pitchBend > 16383U || input.pitchBendSensitivity > 127U)
      return result;
    const auto finite = [](const double value) noexcept {
      return std::isfinite(value);
    };
    const std::array values{input.staticCents, input.partTermA,
                            input.partTermB, input.globalTermA,
                            input.globalTermB, input.pitchEnvelopeCents,
                            input.portamentoCents, input.lfoOutput,
                            input.lfoDepthCents};
    for (const auto value : values)
      if (!finite(value)) return result;
    result.pitchBendCents =
        (static_cast<double>(input.pitchBend) - 8192.0) / 8192.0 *
        static_cast<double>(input.pitchBendSensitivity) * 100.0;
    const auto raw = input.staticCents + input.partTermA + input.partTermB +
        input.globalTermA + input.globalTermB + input.pitchEnvelopeCents +
        input.portamentoCents + input.lfoOutput * input.lfoDepthCents +
        result.pitchBendCents;
    if (!finite(raw)) return {};
    result.sumCents = std::clamp(raw, -9600.0, 9600.0);
    result.ratioClamped = result.sumCents != raw;
    const auto quantizedIndex = static_cast<std::int64_t>(
        std::floor(result.sumCents * 10.0 +
                   (result.sumCents >= 0.0 ? 0.5 : -0.5)));
    constexpr std::int64_t octavePeriod = 12000;
    auto octave = quantizedIndex / octavePeriod;
    auto fraction = quantizedIndex % octavePeriod;
    if (fraction < 0) {
      fraction += octavePeriod;
      --octave;
    }
    result.ownerTableIndex = static_cast<std::int32_t>(quantizedIndex);
    result.ownerTableFraction = static_cast<std::uint16_t>(fraction);
    result.ownerTableOctave = static_cast<std::int16_t>(octave);
    result.ratio = std::exp2(result.sumCents / 1200.0);
    result.resolved = std::isfinite(result.ratio) && result.ratio > 0.0;
    return result;
  }

  [[nodiscard]] static Vsc32PitchJoinResult resolve(
      const Vsc32PitchJoinInput& input,
      const Vsc32RendererControlFrame& controls) noexcept {
    auto joined = input;
    joined.pitchBend = controls.pitchBend;
    joined.pitchBendSensitivity = controls.pitchBendSensitivity;
    return resolve(joined);
  }
};

// Fixed-capacity consumer for the additive pitch stage.  Inputs are prepared
// value terms; resolved joins are copied into native storage for a subsequent
// optional owner-table lookup without allocating on the realtime path.
class Vsc32PitchJoinConsumer final {
public:
  static constexpr std::size_t capacity = Vsc32VoiceAllocator::capacity;
  static_assert(capacity == Vsc32PitchJoinContract::nativeCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32PitchJoinInput> inputs) noexcept {
    if (inputs.size() > capacity) return false;
    for (const auto& input : inputs)
      if (!Vsc32PitchJoin::resolve(input).valid()) return false;
    frames_.fill({});
    for (std::size_t index = 0U; index < inputs.size(); ++index) {
      const auto frame = Vsc32PitchJoin::resolve(inputs[index]);
      frames_[index] = frame;
    }
    count_ = inputs.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32PitchJoinResult& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32PitchJoinResult, capacity> frames_{};
  std::size_t count_{};
};

// Caller-owned pitch lookup planes.  The recovered converter addresses the
// fractional term as a low byte plus a 0..46 high-byte bucket and then applies
// a signed octave factor.  Keeping the spans external lets a future fixture
// provide the exact owner payload without embedding proprietary tables.
struct Vsc32PitchTableView {
  std::span<const float> lowBytePlane{};
  std::span<const float> highBytePlane{};
  std::span<const float> positiveOctaves{};
  std::span<const float> negativeOctaves{};

  [[nodiscard]] bool valid() const noexcept {
    if (lowBytePlane.size() < 256U || highBytePlane.size() < 47U ||
        positiveOctaves.size() < 9U || negativeOctaves.size() < 9U)
      return false;
    const auto finitePositive = [](const std::span<const float> values) {
      for (const auto value : values)
        if (!std::isfinite(value) || value <= 0.0F) return false;
      return true;
    };
    return finitePositive(lowBytePlane.first(256U)) &&
           finitePositive(highBytePlane.first(47U)) &&
           finitePositive(positiveOctaves.first(9U)) &&
           finitePositive(negativeOctaves.first(9U));
  }
};

class Vsc32PitchTableJoin final {
public:
  [[nodiscard]] static bool resolve(const Vsc32PitchJoinResult& joined,
                                    const Vsc32PitchTableView& tables,
                                    float& outputRatio) noexcept {
    outputRatio = 0.0F;
    if (!joined.valid() || !tables.valid()) return false;
    const auto fraction = joined.ownerTableFraction;
    const auto lowIndex = static_cast<std::size_t>(fraction & 0xffU);
    const auto highIndex = static_cast<std::size_t>(fraction >> 8U);
    const auto octaveIndex = static_cast<std::size_t>(
        joined.ownerTableOctave < 0 ? -joined.ownerTableOctave
                                    : joined.ownerTableOctave);
    const auto low = tables.lowBytePlane[lowIndex];
    const auto high = tables.highBytePlane[highIndex];
    const auto octave = joined.ownerTableOctave < 0
                            ? tables.negativeOctaves[octaveIndex]
                            : tables.positiveOctaves[octaveIndex];
    const auto ratio = static_cast<double>(low) * static_cast<double>(high) *
                       static_cast<double>(octave);
    if (!std::isfinite(ratio) || ratio <= 0.0) return false;
    outputRatio = static_cast<float>(ratio);
    return std::isfinite(outputRatio) && outputRatio > 0.0F;
  }
};

// Fixed-capacity consumer for owner-table pitch values.  The lookup planes
// remain caller-owned prepared inputs; only the finite ratio results are
// retained in the realtime handoff.
struct Vsc32PitchTableValueFrame {
  float ratio{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && std::isfinite(ratio) && ratio > 0.0F;
  }
};

class Vsc32PitchTableJoinConsumer final {
public:
  static constexpr std::size_t capacity = Vsc32VoiceAllocator::capacity;
  static_assert(capacity == Vsc32PitchTableJoinContract::nativeCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32PitchJoinResult> joined,
      const Vsc32PitchTableView& tables) noexcept {
    if (joined.size() > capacity) return false;
    for (std::size_t index = 0U; index < joined.size(); ++index) {
      float ratio = 0.0F;
      if (!Vsc32PitchTableJoin::resolve(joined[index], tables, ratio))
        return false;
    }
    frames_.fill({});
    for (std::size_t index = 0U; index < joined.size(); ++index) {
      float ratio = 0.0F;
      (void)Vsc32PitchTableJoin::resolve(joined[index], tables, ratio);
      frames_[index] = {ratio, true};
    }
    count_ = joined.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32PitchTableValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32PitchTableValueFrame, capacity> frames_{};
  std::size_t count_{};
};

// Complete value-only join for one active voice.  The channel frame carries
// the mutable MIDI controls while the voice record carries lifecycle,
// velocity, source-port, envelope, and sample-cursor state.  Keeping the two
// together makes the renderer handoff explicit and prevents a consumer from
// silently joining a voice to the wrong port or dropping attack velocity.
struct Vsc32VoiceRenderFrame {
  Vsc32VoiceStateContract voice{};
  Vsc32RendererControlFrame controls{};
  Vsc32ModulationFrame modulation{};
  Vsc32ModulationRenderFrame modulationRender{};
  Vsc32ToneModifyRenderFrame toneModifyRender{};
  Vsc32RpnTuningFrame tuning{};
  Vsc32ParameterSelectorFrame parameterSelector{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return voice.valid() && controls.valid() &&
           modulation.valid() && modulationRender.valid() &&
           toneModifyRender.valid() && tuning.valid() &&
           parameterSelector.valid() &&
           voice.port == controls.port &&
           voice.channel == controls.channel && modulation.port == voice.port &&
           modulation.channel == voice.channel && tuning.port == voice.port &&
           tuning.channel == voice.channel &&
           parameterSelector.port == voice.port &&
           parameterSelector.channel == voice.channel;
  }
};

[[nodiscard]] inline Vsc32VoiceRenderFrame captureVsc32VoiceRenderFrame(
  const Vsc32VoiceStateContract& voice,
    const Vsc32RendererControlFrame& controls) noexcept {
  return {voice, controls, captureVsc32ModulationFrame(controls),
          Vsc32ModulationRenderJoin::resolve(controls),
          Vsc32ToneModifyRenderJoin::resolve(controls),
          Vsc32RpnTuningJoin::resolve(controls),
          Vsc32ParameterSelectorJoin::resolve(controls)};
}

// GS master-tune bytes are copied without guessing the owner's fixed-point
// conversion. The four-byte wire value is a global state input and must stay
// distinct from the per-part RPN fine/coarse tuning frame.
struct Vsc32GlobalTuningContract {
  static constexpr std::uint16_t minimumPackedValue = 0x018U;
  static constexpr std::uint16_t maximumPackedValue = 0x7e8U;
  static constexpr std::uint16_t centrePackedValue = 0x400U;
  bool fourRawBytesForwarded{true};
  bool rawSevenBitDomainPreserved{true};
  bool lowNibblesPacked{true};
  bool packedRangeClamped{true};
  bool centreValueBounded{true};
  bool allocationFree{true};
  bool ownerConversionExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return fourRawBytesForwarded && rawSevenBitDomainPreserved &&
           lowNibblesPacked && packedRangeClamped && centreValueBounded &&
           allocationFree && ownerConversionExternal;
  }
};

struct Vsc32GlobalTuningFrame {
  std::array<std::uint8_t, 4> masterTune{0, 4, 0, 0};
  std::uint16_t packedValue{Vsc32GlobalTuningContract::centrePackedValue};
  std::uint16_t effectiveValue{Vsc32GlobalTuningContract::centrePackedValue};

  [[nodiscard]] static constexpr std::uint16_t packLowNibbles(
      const std::array<std::uint8_t, 4>& raw) noexcept {
    return static_cast<std::uint16_t>(
        ((raw[0] & 0x0fU) << 12U) | ((raw[1] & 0x0fU) << 8U) |
        ((raw[2] & 0x0fU) << 4U) | (raw[3] & 0x0fU));
  }

  [[nodiscard]] static constexpr std::uint16_t clampPacked(
      const std::uint16_t value) noexcept {
    return value < Vsc32GlobalTuningContract::minimumPackedValue
               ? Vsc32GlobalTuningContract::minimumPackedValue
               : (value > Vsc32GlobalTuningContract::maximumPackedValue
                      ? Vsc32GlobalTuningContract::maximumPackedValue
                      : value);
  }

  [[nodiscard]] static constexpr Vsc32GlobalTuningFrame fromRaw(
      const std::array<std::uint8_t, 4>& raw) noexcept {
    Vsc32GlobalTuningFrame result;
    result.masterTune = raw;
    result.packedValue = packLowNibbles(raw);
    result.effectiveValue = clampPacked(result.packedValue);
    return result;
  }

  [[nodiscard]] constexpr bool valid() const noexcept {
    return std::all_of(masterTune.begin(), masterTune.end(),
                       [](const std::uint8_t value) { return value < 128U; }) &&
           effectiveValue == clampPacked(packedValue) &&
           effectiveValue >= Vsc32GlobalTuningContract::minimumPackedValue &&
           effectiveValue <= Vsc32GlobalTuningContract::maximumPackedValue;
  }
};

// The GS master-key-shift handler keeps the incoming 7-bit byte observable,
// but bounds the effective pitch control to the documented 0x28..0x58 range.
// The owner applies the resulting centred pitch delta downstream.
struct Vsc32GlobalKeyShiftContract {
  static constexpr std::uint8_t minimumValue = 0x28U;
  static constexpr std::uint8_t maximumValue = 0x58U;
  static constexpr std::uint8_t centreValue = 0x40U;
  bool rawValuePreserved{true};
  bool effectiveRangeClamped{true};
  bool centredDeltaExposed{true};
  bool allocationFree{true};
  bool ownerConversionExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return rawValuePreserved && effectiveRangeClamped &&
           centredDeltaExposed && allocationFree && ownerConversionExternal;
  }

  [[nodiscard]] static constexpr std::uint8_t clamp(
      const std::uint8_t value) noexcept {
    return value < minimumValue
               ? minimumValue
               : (value > maximumValue ? maximumValue : value);
  }
};

// GS master pan has an asymmetric wire rule: zero is consumed as a no-op,
// while every nonzero 7-bit byte becomes the new stored position.
struct Vsc32GlobalPanContract {
  bool zeroIsNoOp{true};
  bool nonzeroValueStored{true};
  bool rawValuePreserved{true};
  bool normalizedPositionExposed{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return zeroIsNoOp && nonzeroValueStored && rawValuePreserved &&
           normalizedPositionExposed && allocationFree;
  }
};

// Global effect parameters are copied as raw documented control values. The
// owner recurrence and cross-send order remain outside this value-only frame.
struct Vsc32GlobalEffectParameterFrame {
  GsReverbState reverb{};
  GsChorusState chorus{};
  GsDelayState delay{};
  GsEqState eq{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return reverb.macro <= 7U && reverb.character <= 7U &&
           reverb.preLowPassFilter <= 7U && reverb.level <= 127U &&
           reverb.time <= 127U && reverb.delayFeedback <= 127U &&
           reverb.predelayTime <= 127U && chorus.macro <= 7U &&
           chorus.preLowPassFilter <= 7U && chorus.level <= 127U &&
           chorus.feedback <= 127U && chorus.delay <= 127U &&
           chorus.rate <= 127U && chorus.depth <= 127U &&
           chorus.sendToReverb <= 127U && chorus.sendToDelay <= 127U &&
           delay.macro <= 9U && delay.preLowPassFilter <= 7U &&
           delay.timeCenter <= 127U && delay.timeRatioLeft <= 127U &&
           delay.timeRatioRight <= 127U && delay.levelCenter <= 127U &&
           delay.levelLeft <= 127U && delay.levelRight <= 127U &&
           delay.level <= 127U && delay.feedback <= 127U &&
            delay.sendToReverb <= 127U && eq.lowFrequency <= 1U &&
            eq.highFrequency <= 1U && eq.lowGainDb >= -64 &&
           eq.lowGainDb <= 63 && eq.highGainDb >= -64 && eq.highGainDb <= 63;
  }
};

// Global performance/control frame paired with the per-part frame above.
// Master controls come from GS module state; effect-enable switches and the
// selected internal rate come from the typed VSC performance settings.
struct Vsc32GlobalControlFrame {
  float masterVolumeGain{1.0F};
  std::uint8_t rawMasterVolume{127};
  float performanceVolumeGain{0.8F};
  std::uint8_t performanceVolumePercent{80};
  float masterPanPosition{0.5F};
  std::uint8_t rawMasterPan{64};
  std::uint8_t masterKeyShift{64};
  std::uint8_t rawMasterKeyShift{64};
  std::uint16_t universalMasterFineTune{8192};
  std::uint8_t universalMasterCoarseTune{64};
  Vsc32SampleRate sampleRate{Vsc32SampleRate::hz22050};
  std::uint16_t maxPolyphony{64};
  std::uint8_t cpuLoadLimitPercent{70};
  std::uint16_t responseTenthsMs{4'535};
  bool reverbEnabled{true};
  bool chorusEnabled{true};
  bool delayEnabled{true};
  bool tvfEnabled{true};
  Vsc32GlobalTuningFrame tuning{};
  Vsc32GlobalEffectParameterFrame effects{};
  // Universal realtime 04/05 lists are preserved alongside the named GS
  // effect frame so a downstream native consumer never needs to reach back
  // into mutable MidiGlobalState. Values remain raw 7-bit bytes; private
  // field-index meaning and audible recurrence stay evidence-bound.
  std::array<std::uint8_t, 2> universalReverbParameters{};
  std::array<std::uint8_t, 5> universalChorusParameters{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return vsc32FiniteFloat(masterVolumeGain) && masterVolumeGain >= 0.0F &&
           masterVolumeGain <= 1.0F && rawMasterVolume < 128U &&
            vsc32FiniteFloat(performanceVolumeGain) &&
            performanceVolumeGain >= 0.0F && performanceVolumeGain <= 1.0F &&
           performanceVolumePercent <= 100U &&
           vsc32FiniteFloat(masterPanPosition) && masterPanPosition >= 0.0F &&
           masterPanPosition <= 1.0F &&
           rawMasterPan < 128U &&
           masterKeyShift >= Vsc32GlobalKeyShiftContract::minimumValue &&
           masterKeyShift <= Vsc32GlobalKeyShiftContract::maximumValue &&
           rawMasterKeyShift < 128U && maxPolyphony > 0U &&
           universalMasterFineTune <= 16383U &&
           universalMasterCoarseTune < 128U &&
           maxPolyphony <= 128U && cpuLoadLimitPercent <= 100U &&
            responseTenthsMs > 0U &&
            tuning.valid() && effects.valid() &&
            std::all_of(universalReverbParameters.begin(),
                       universalReverbParameters.end(),
                       [](const std::uint8_t value) { return value < 128U; }) &&
            std::all_of(universalChorusParameters.begin(),
                       universalChorusParameters.end(),
                       [](const std::uint8_t value) { return value < 128U; }) &&
            (sampleRate == Vsc32SampleRate::hz11025 ||
            sampleRate == Vsc32SampleRate::hz22050 ||
            sampleRate == Vsc32SampleRate::hz44100);
  }
};

// Performance-page effect switches are a separate value-only join from the
// effect recurrence itself.  The switches gate routing at the ADEL boundary;
// TVF filtering and the private delay/chorus/reverb equations remain external.
struct Vsc32EffectSwitchJoinContract {
  bool reverbGate{true};
  bool chorusGate{true};
  bool delayGate{true};
  bool tvfGate{true};
  bool allocationFree{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return reverbGate && chorusGate && delayGate && tvfGate &&
           allocationFree && recurrenceExternal;
  }
};

struct Vsc32GlobalEffectParameterJoinContract {
  bool reverbParametersForwarded{true};
  bool chorusParametersForwarded{true};
  bool delayParametersForwarded{true};
  bool eqParametersForwarded{true};
  bool eqSignedGainBoundsValidated{true};
  bool eqFrequencyDomainValidated{true};
  bool effectSelectorDomainsValidated{true};
  bool rawControlDomainsPreserved{true};
  bool documentedClampsApplied{true};
  bool documentedNoOpSpansPreserved{true};
  bool allocationFree{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return reverbParametersForwarded && chorusParametersForwarded &&
           delayParametersForwarded && eqParametersForwarded &&
            eqSignedGainBoundsValidated && eqFrequencyDomainValidated &&
            effectSelectorDomainsValidated &&
            rawControlDomainsPreserved &&
           documentedClampsApplied && documentedNoOpSpansPreserved &&
           allocationFree && recurrenceExternal;
  }
};

// The recovered VSC delay control writer (FUN_001A7151) accepts selectors
// 2..10 and writes nine byte-sized destinations. Selectors 2..4 have the
// narrower minimum/maximum domains; selectors 5..10 retain the full 7-bit
// range. The owner sets one shared dirty latch after every accepted write,
// including a write that leaves the value unchanged. This value-only contract
// preserves that boundary without exposing owner globals or requiring an
// owner DLL/runtime dependency.
struct Vsc32DelayControlWriterContract {
  static constexpr std::uint32_t firstSelector = 2U;
  static constexpr std::uint32_t lastSelector = 10U;
  static constexpr std::size_t controlCount = 9U;

  bool selectorRangeBound{true};
  bool selectorTargetMapBound{true};
  bool minimumClampsBound{true};
  bool maximumClampsBound{true};
  bool invalidSelectorNoOp{true};
  bool dirtyLatchOnAcceptedWrite{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return selectorRangeBound && selectorTargetMapBound &&
           minimumClampsBound && maximumClampsBound && invalidSelectorNoOp &&
           dirtyLatchOnAcceptedWrite && allocationFree;
  }

  [[nodiscard]] static constexpr bool selectorValid(
      const std::uint32_t selector) noexcept {
    return selector >= firstSelector && selector <= lastSelector;
  }

  [[nodiscard]] static constexpr std::size_t targetIndex(
      const std::uint32_t selector) noexcept {
    return selectorValid(selector)
               ? static_cast<std::size_t>(selector - firstSelector)
               : controlCount;
  }

  [[nodiscard]] static constexpr std::uint8_t minimum(
      const std::uint32_t selector) noexcept {
    return selector >= 2U && selector <= 4U ? 1U : 0U;
  }

  [[nodiscard]] static constexpr std::uint8_t maximum(
      const std::uint32_t selector) noexcept {
    return selector == 2U ? 0x73U
                          : ((selector == 3U || selector == 4U) ? 0x78U
                                                                   : 0x7fU);
  }
};

struct Vsc32DelayControlFrame {
  // Selector order is 2,3,4,5,6,7,8,9,10. The frame intentionally excludes
  // the separate macro and pre-filter selectors, which have their own
  // documented domains in GsDelayState.
  std::array<std::uint8_t, Vsc32DelayControlWriterContract::controlCount>
      values{};
  bool dirty{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return std::all_of(values.begin(), values.end(),
                       [](const std::uint8_t value) { return value < 128U; });
  }
};

class Vsc32DelayControlWriter final {
public:
  [[nodiscard]] static constexpr bool apply(
      Vsc32DelayControlFrame& frame, const std::uint32_t selector,
      const std::uint8_t input) noexcept {
    if (!frame.valid() || !Vsc32DelayControlWriterContract::selectorValid(
                              selector))
      return false;
    const auto index = Vsc32DelayControlWriterContract::targetIndex(selector);
    const auto bounded = std::clamp(
        input, Vsc32DelayControlWriterContract::minimum(selector),
        Vsc32DelayControlWriterContract::maximum(selector));
    frame.values[index] = bounded;
    frame.dirty = true;
    return true;
  }
};

// The recovered VSC chorus control writer (FUN_001A702E) accepts selector 0
// and selectors 2..7. Selector 0 targets the final byte in the seven-byte
// owner block; selectors 2..7 target the first six bytes in order. The input
// byte is copied without a clamp and every accepted write sets the shared
// dirty latch. Selector 1 and all selectors above 7 return without mutation.
struct Vsc32ChorusControlWriterContract {
  static constexpr std::size_t controlCount = 7U;

  bool selectorRangeBound{true};
  bool selectorTargetMapBound{true};
  bool rawBytePreserved{true};
  bool invalidSelectorNoOp{true};
  bool dirtyLatchOnAcceptedWrite{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return selectorRangeBound && selectorTargetMapBound && rawBytePreserved &&
           invalidSelectorNoOp && dirtyLatchOnAcceptedWrite && allocationFree;
  }

  [[nodiscard]] static constexpr bool selectorValid(
      const std::uint32_t selector) noexcept {
    return selector == 0U || (selector >= 2U && selector <= 7U);
  }

  [[nodiscard]] static constexpr std::size_t targetIndex(
      const std::uint32_t selector) noexcept {
    return selector == 0U
               ? controlCount - 1U
               : (selector >= 2U && selector <= 7U
                      ? static_cast<std::size_t>(selector - 2U)
                      : controlCount);
  }
};

struct Vsc32ChorusControlFrame {
  // The fixed slots correspond to owner destinations 0x1A3948..0x1A394E.
  std::array<std::uint8_t, Vsc32ChorusControlWriterContract::controlCount>
      values{};
  bool dirty{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return std::all_of(values.begin(), values.end(),
                       [](const std::uint8_t value) { return value < 128U; });
  }
};

class Vsc32ChorusControlWriter final {
public:
  [[nodiscard]] static constexpr bool apply(
      Vsc32ChorusControlFrame& frame, const std::uint32_t selector,
      const std::uint8_t input) noexcept {
    if (!frame.valid() || !Vsc32ChorusControlWriterContract::selectorValid(
                              selector))
      return false;
    frame.values[Vsc32ChorusControlWriterContract::targetIndex(selector)] =
        input;
    frame.dirty = true;
    return true;
  }
};

// The recovered VSC reverb control writer (FUN_001A6F55) accepts selectors
// 1, 3, 4, and 5. Selector 1 is clamped to the 0..7 macro domain; selectors
// 3/4/5 copy their raw byte unchanged. The selector-to-destination order is
// intentionally non-contiguous (3->slot 0, 1->slot 1, 4->slot 2, 5->slot 3).
// Selector 2 and all other values return without mutation. Accepted writes
// set the shared dirty latch.
struct Vsc32ReverbControlWriterContract {
  static constexpr std::size_t controlCount = 4U;

  bool selectorSetBound{true};
  bool selectorTargetMapBound{true};
  bool macroClampBound{true};
  bool rawBytePreserved{true};
  bool invalidSelectorNoOp{true};
  bool dirtyLatchOnAcceptedWrite{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return selectorSetBound && selectorTargetMapBound && macroClampBound &&
           rawBytePreserved && invalidSelectorNoOp &&
           dirtyLatchOnAcceptedWrite && allocationFree;
  }

  [[nodiscard]] static constexpr bool selectorValid(
      const std::uint32_t selector) noexcept {
    return selector == 1U || selector == 3U || selector == 4U ||
           selector == 5U;
  }

  [[nodiscard]] static constexpr std::size_t targetIndex(
      const std::uint32_t selector) noexcept {
    return selector == 3U
               ? 0U
               : (selector == 1U ? 1U : (selector == 4U ? 2U :
                                                        (selector == 5U ? 3U
                                                                        : controlCount)));
  }
};

struct Vsc32ReverbControlFrame {
  // Fixed slots correspond to owner destinations 0x001a3940..0x001a3943.
  // Raw bytes are retained here; any upstream 7-bit protocol validation is a
  // separate ingress concern.
  std::array<std::uint8_t, Vsc32ReverbControlWriterContract::controlCount>
      values{};
  bool dirty{};

  [[nodiscard]] constexpr bool valid() const noexcept { return true; }
};

class Vsc32ReverbControlWriter final {
public:
  [[nodiscard]] static constexpr bool apply(
      Vsc32ReverbControlFrame& frame, const std::uint32_t selector,
      const std::uint8_t input) noexcept {
    if (!frame.valid() || !Vsc32ReverbControlWriterContract::selectorValid(
                              selector))
      return false;
    const auto index = Vsc32ReverbControlWriterContract::targetIndex(selector);
    frame.values[index] = selector == 1U ? std::min<std::uint8_t>(input, 7U)
                                         : input;
    frame.dirty = true;
    return true;
  }
};

enum class Vsc32ReverbProcessorPath : std::uint8_t {
  disabled = 0,
  macroZeroToFive = 1,
  macroSixToSeven = 2,
};

enum class Vsc32ReverbProcessorImplementation : std::uint8_t {
  none = 0,
  x87 = 1,
  sse = 2,
};

// FUN_001B3050 selects the enabled reverb processor from the clamped macro:
// macros 0..5 use the main reverb path, macros 6..7 use the delay branch, and
// the owner mode selects x87 versus SSE. Disabled effects do not dispatch a
// processor. This contract exposes only that routing decision; processor
// state, coefficients, and recurrence remain owner/prepared-model concerns.
struct Vsc32ReverbProcessorSelectionContract {
  bool enabledGateBound{true};
  bool macroDomainBound{true};
  bool branchThresholdBound{true};
  bool implementationModeBound{true};
  bool disabledPathBound{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return enabledGateBound && macroDomainBound && branchThresholdBound &&
           implementationModeBound && disabledPathBound && allocationFree;
  }
};

struct Vsc32ReverbProcessorSelectionFrame {
  Vsc32ReverbProcessorPath path{Vsc32ReverbProcessorPath::disabled};
  Vsc32ReverbProcessorImplementation implementation{
      Vsc32ReverbProcessorImplementation::none};
  std::uint8_t macro{};
  bool enabled{};
  bool validInput{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (!validInput || macro > 7U || static_cast<std::uint8_t>(path) > 2U ||
        static_cast<std::uint8_t>(implementation) > 2U)
      return false;
    if (!enabled)
      return path == Vsc32ReverbProcessorPath::disabled &&
             implementation == Vsc32ReverbProcessorImplementation::none;
    return path != Vsc32ReverbProcessorPath::disabled &&
           implementation != Vsc32ReverbProcessorImplementation::none &&
           ((macro < 6U && path == Vsc32ReverbProcessorPath::macroZeroToFive) ||
            (macro >= 6U && path == Vsc32ReverbProcessorPath::macroSixToSeven));
  }
};

class Vsc32ReverbProcessorSelector final {
public:
  [[nodiscard]] static constexpr Vsc32ReverbProcessorSelectionFrame resolve(
      const bool enabled, const std::uint8_t macro,
      const bool sseMode) noexcept {
    if (macro > 7U)
      return {Vsc32ReverbProcessorPath::disabled,
              Vsc32ReverbProcessorImplementation::none, 0U, false, false};
    if (!enabled) return {Vsc32ReverbProcessorPath::disabled,
                          Vsc32ReverbProcessorImplementation::none, macro,
                          false, true};
    return {macro < 6U ? Vsc32ReverbProcessorPath::macroZeroToFive
                       : Vsc32ReverbProcessorPath::macroSixToSeven,
            sseMode ? Vsc32ReverbProcessorImplementation::sse
                    : Vsc32ReverbProcessorImplementation::x87,
            macro, true, true};
  }
};

// FUN_001B2FF0 compares the previously-applied reverb macro/parameter pair
// with the current pair.  A macro change always marks the effect dirty.  A
// parameter change marks it dirty only for the delay-branch macros 6 and 7;
// all other unchanged-macro cases dispatch the existing apply path.  This is
// a value-only decision boundary: the owner rebuild/apply routine and its
// private state remain external.
enum class Vsc32ReverbDirtyLatchAction : std::uint8_t {
  apply = 0,
  markDirty = 1,
};

struct Vsc32ReverbDirtyLatchContract {
  bool cachedMacroCompareBound{true};
  bool cachedParameterCompareBound{true};
  bool macroChangeMarksDirty{true};
  bool delayBranchParameterChangeMarksDirty{true};
  bool mainPathParameterChangeApplies{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return cachedMacroCompareBound && cachedParameterCompareBound &&
           macroChangeMarksDirty && delayBranchParameterChangeMarksDirty &&
           mainPathParameterChangeApplies && allocationFree;
  }
};

struct Vsc32ReverbDirtyLatchFrame {
  std::uint8_t cachedMacro{};
  std::uint8_t cachedParameter{};
  std::uint8_t currentMacro{};
  std::uint8_t currentParameter{};
  Vsc32ReverbDirtyLatchAction action{Vsc32ReverbDirtyLatchAction::apply};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return static_cast<std::uint8_t>(action) <=
           static_cast<std::uint8_t>(Vsc32ReverbDirtyLatchAction::markDirty);
  }
};

class Vsc32ReverbDirtyLatch final {
public:
  [[nodiscard]] static constexpr Vsc32ReverbDirtyLatchFrame resolve(
      const std::uint8_t cachedMacro, const std::uint8_t cachedParameter,
      const std::uint8_t currentMacro,
      const std::uint8_t currentParameter) noexcept {
    const bool macroChanged = cachedMacro != currentMacro;
    const bool delayParameterChanged =
        cachedParameter != currentParameter &&
        (currentMacro == 6U || currentMacro == 7U);
    return {cachedMacro, cachedParameter, currentMacro, currentParameter,
            (macroChanged || delayParameterChanged)
                ? Vsc32ReverbDirtyLatchAction::markDirty
                : Vsc32ReverbDirtyLatchAction::apply};
  }
};

// The delay-branch entry (FUN_001CFFD0) derives its ring index mask from the
// fixed renderer block size and multiplies that size by 0x20 for a stride
// value.  Only this geometry is promoted here; ring storage and recurrence
// remain owner/prepared-model state.
struct Vsc32DelayRingGeometryContract {
  static constexpr std::uint32_t strideMultiplier = 0x20U;
  static constexpr std::uint32_t frames11025 = 125U;
  static constexpr std::uint32_t frames22050 = 250U;
  static constexpr std::uint32_t frames44100 = 500U;

  bool supportedBlockSizesBound{true};
  bool ringMaskMappingBound{true};
  bool strideMultiplyBound{true};
  bool allocationFree{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return strideMultiplier == 0x20U && supportedBlockSizesBound &&
           ringMaskMappingBound && strideMultiplyBound && allocationFree &&
           recurrenceExternal;
  }
};

struct Vsc32DelayRingGeometryFrame {
  std::uint32_t blockFrames{};
  std::uint32_t ringIndexMask{};
  std::uint32_t strideUnits{};
  bool resolved{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return resolved &&
           (blockFrames == Vsc32DelayRingGeometryContract::frames11025 ||
            blockFrames == Vsc32DelayRingGeometryContract::frames22050 ||
            blockFrames == Vsc32DelayRingGeometryContract::frames44100) &&
           ((blockFrames == 125U && ringIndexMask == 0x1fffU) ||
            (blockFrames == 250U && ringIndexMask == 0x3fffU) ||
            (blockFrames == 500U && ringIndexMask == 0x7fffU)) &&
           strideUnits == blockFrames *
                              Vsc32DelayRingGeometryContract::strideMultiplier;
  }
};

class Vsc32DelayRingGeometry final {
public:
  [[nodiscard]] static constexpr Vsc32DelayRingGeometryFrame resolve(
      const std::uint32_t blockFrames) noexcept {
    std::uint32_t mask = 0U;
    switch (blockFrames) {
      case Vsc32DelayRingGeometryContract::frames11025:
        mask = 0x1fffU;
        break;
      case Vsc32DelayRingGeometryContract::frames22050:
        mask = 0x3fffU;
        break;
      case Vsc32DelayRingGeometryContract::frames44100:
        mask = 0x7fffU;
        break;
      default:
        return {};
    }
    return {blockFrames,
            mask,
            blockFrames * Vsc32DelayRingGeometryContract::strideMultiplier,
            true};
  }
};

// FUN_001CFFD0 performs 25 masked cursor decrements for each renderer frame
// before publishing the ring cursor.  Expose that deterministic cursor law
// separately from the delay samples and recurrence that consume the ring.
struct Vsc32DelayRingCursorContract {
  static constexpr std::uint32_t decrementsPerFrame = 25U;

  bool cursorStartBound{true};
  bool decrementsPerFrameBound{true};
  bool maskedWrapBound{true};
  bool allocationFree{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return decrementsPerFrame == 25U && cursorStartBound &&
           decrementsPerFrameBound && maskedWrapBound && allocationFree &&
           recurrenceExternal;
  }
};

struct Vsc32DelayRingCursorFrame {
  std::uint32_t initialCursor{};
  std::uint32_t finalCursor{};
  std::uint32_t ringIndexMask{};
  std::uint32_t blockFrames{};
  std::uint32_t decrementCount{};
  bool resolved{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto geometry = Vsc32DelayRingGeometry::resolve(blockFrames);
    return resolved && geometry.valid() && ringIndexMask == geometry.ringIndexMask &&
           initialCursor <= ringIndexMask && finalCursor <= ringIndexMask &&
           decrementCount ==
               blockFrames * Vsc32DelayRingCursorContract::decrementsPerFrame &&
           finalCursor ==
               ((initialCursor - decrementCount) & ringIndexMask);
  }
};

class Vsc32DelayRingCursor final {
public:
  [[nodiscard]] static constexpr Vsc32DelayRingCursorFrame resolve(
      const std::uint32_t initialCursor,
      const Vsc32DelayRingGeometryFrame& geometry) noexcept {
    if (!geometry.valid() || initialCursor > geometry.ringIndexMask) return {};
    const auto decrements =
        geometry.blockFrames * Vsc32DelayRingCursorContract::decrementsPerFrame;
    return {initialCursor,
            (initialCursor - decrements) & geometry.ringIndexMask,
            geometry.ringIndexMask,
            geometry.blockFrames,
            decrements,
            true};
  }
};

// FUN_001D404C clears the delay-branch scalar accumulators and the complete
// rate-selected float ring while leaving the published cursor word untouched.
// The caller owns the storage; this contract exposes the bounded clear
// operation without importing the owner's buffers or recurrence implementation.
struct Vsc32DelayRingClearContract {
  bool rateGeometryBound{true};
  bool scalarStateResetBound{true};
  bool ringWordZeroingBound{true};
  bool cursorPreserved{true};
  bool allocationFree{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return rateGeometryBound && scalarStateResetBound &&
           ringWordZeroingBound && cursorPreserved && allocationFree &&
           recurrenceExternal;
  }
};

struct Vsc32DelayRingClearFrame {
  std::uint32_t blockFrames{};
  std::uint32_t ringIndexMask{};
  std::uint32_t ringWordCount{};
  bool scalarStateReset{};
  bool ringWordsReset{};
  bool cursorPreserved{};
  bool resolved{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto geometry = Vsc32DelayRingGeometry::resolve(blockFrames);
    return resolved && geometry.valid() && ringIndexMask == geometry.ringIndexMask &&
           ringWordCount == ringIndexMask + 1U && scalarStateReset &&
           ringWordsReset && cursorPreserved;
  }
};

class Vsc32DelayRingClear final {
public:
  [[nodiscard]] static constexpr Vsc32DelayRingClearFrame resolve(
      const std::uint32_t blockFrames) noexcept {
    const auto geometry = Vsc32DelayRingGeometry::resolve(blockFrames);
    if (!geometry.valid()) return {};
    return {blockFrames,
            geometry.ringIndexMask,
            geometry.ringIndexMask + 1U,
            true,
            true,
            true,
            true};
  }

  template <typename Sample>
  [[nodiscard]] static bool clear(
      const Vsc32DelayRingClearFrame& frame, std::span<Sample> ring,
      Sample& scalarStateA, Sample& scalarStateB,
      const std::uint32_t cursorBefore, std::uint32_t& cursorAfter) noexcept {
    if (!frame.valid() || ring.size() != frame.ringWordCount ||
        cursorBefore > frame.ringIndexMask || cursorAfter != cursorBefore)
      return false;
    std::fill(ring.begin(), ring.end(), Sample{});
    scalarStateA = Sample{};
    scalarStateB = Sample{};
    cursorAfter = cursorBefore;
    return true;
  }
};

inline Vsc32DelayRingClearFrame Vsc32EffectTransitionState::delayRingClearFrame(
    const std::uint32_t blockFrames) const noexcept {
  if (phase_ != Vsc32EffectUpdatePhase::clear) return {};
  const auto clearFrame = Vsc32DelayRingClear::resolve(blockFrames);
  if (!clearFrame.valid() || cursor_ > clearFrame.ringIndexMask) return {};
  return clearFrame;
}

// FUN_001B2500 dispatches effect updates through four native states.  The
// preflight consumes a dirty latch or a disabled-to-enabled edge, then runs
// the ramp, clear, and apply states in order before returning to idle.  Keep
// the state machine value-only: processor selection, private coefficients, and
// delay/reverb recurrence remain downstream owner responsibilities.
enum class Vsc32EffectDispatcherState : std::uint8_t {
  idle = 0,
  ramp = 1,
  clear = 2,
  apply = 3,
};

struct Vsc32EffectDispatcherContract {
  bool fourStateProtocol{true};
  bool dirtyPreflightBound{true};
  bool enableEdgeBound{true};
  bool processorSelectionBound{true};
  bool clearDispatchBound{true};
  bool applyDispatchBound{true};
  bool allocationFree{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return fourStateProtocol && dirtyPreflightBound && enableEdgeBound &&
           processorSelectionBound && clearDispatchBound &&
           applyDispatchBound && allocationFree && recurrenceExternal;
  }
};

struct Vsc32EffectDispatcherFrame {
  Vsc32EffectDispatcherState executedState{Vsc32EffectDispatcherState::idle};
  Vsc32EffectDispatcherState nextState{Vsc32EffectDispatcherState::idle};
  bool enabled{};
  bool previousEnabled{};
  bool dirtyConsumed{};
  bool enableEdge{};
  bool processorSelectionRequested{};
  bool clearRequested{};
  bool applyRequested{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto executed = static_cast<std::uint8_t>(executedState);
    const auto next = static_cast<std::uint8_t>(nextState);
    if (executed > 3U || next > 3U ||
        enableEdge != (!previousEnabled && enabled) ||
        clearRequested !=
            (executedState == Vsc32EffectDispatcherState::clear) ||
        applyRequested !=
            (executedState == Vsc32EffectDispatcherState::apply) ||
        processorSelectionRequested !=
            (executedState == Vsc32EffectDispatcherState::idle ||
             executedState == Vsc32EffectDispatcherState::ramp ||
             executedState == Vsc32EffectDispatcherState::apply))
      return false;
    const auto expectedNext =
        executedState == Vsc32EffectDispatcherState::ramp
            ? Vsc32EffectDispatcherState::clear
            : executedState == Vsc32EffectDispatcherState::clear
                  ? Vsc32EffectDispatcherState::apply
                  : Vsc32EffectDispatcherState::idle;
    return nextState == expectedNext &&
           (!dirtyConsumed ||
            executedState == Vsc32EffectDispatcherState::ramp);
  }
};

class Vsc32EffectDispatcher final {
public:
  void reset(const bool enabled = false) noexcept {
    state_ = Vsc32EffectDispatcherState::idle;
    previousEnabled_ = enabled;
    dirty_ = false;
  }

  void requestParameterChange() noexcept { dirty_ = true; }

  [[nodiscard]] Vsc32EffectDispatcherFrame step(
      const bool enabled) noexcept {
    const auto previousEnabled = previousEnabled_;
    bool dirtyConsumed = false;
    bool enableEdge = !previousEnabled && enabled;
    if (state_ == Vsc32EffectDispatcherState::idle) {
      if (dirty_) {
        dirty_ = false;
        dirtyConsumed = true;
        state_ = Vsc32EffectDispatcherState::ramp;
      }
      if (enableEdge) state_ = Vsc32EffectDispatcherState::ramp;
    }

    const auto executed = state_;
    Vsc32EffectDispatcherState next =
        executed == Vsc32EffectDispatcherState::ramp
            ? Vsc32EffectDispatcherState::clear
            : executed == Vsc32EffectDispatcherState::clear
                  ? Vsc32EffectDispatcherState::apply
                  : Vsc32EffectDispatcherState::idle;
    state_ = next;
    previousEnabled_ = enabled;
    return {executed,
            next,
            enabled,
            previousEnabled,
            dirtyConsumed,
            enableEdge,
            executed == Vsc32EffectDispatcherState::idle ||
                executed == Vsc32EffectDispatcherState::ramp ||
                executed == Vsc32EffectDispatcherState::apply,
            executed == Vsc32EffectDispatcherState::clear,
            executed == Vsc32EffectDispatcherState::apply};
  }

  [[nodiscard]] Vsc32EffectDispatcherState state() const noexcept {
    return state_;
  }
  [[nodiscard]] bool pendingParameterChange() const noexcept { return dirty_; }
  [[nodiscard]] bool previousEnabled() const noexcept {
    return previousEnabled_;
  }

private:
  Vsc32EffectDispatcherState state_{Vsc32EffectDispatcherState::idle};
  bool previousEnabled_{};
  bool dirty_{};
};

// FUN_001B2680 repeatedly scales caller-owned effect timing deltas by the
// selected sample rate over a 32-kHz base and forces every zero result to one
// sample.  Preserve that arithmetic as a value-only boundary; the preset
// tables and the private effect recurrence remain external.
struct Vsc32EffectTimingStepContract {
  static constexpr std::uint32_t baseRate = 32000U;

  bool sampleRateScaleBound{true};
  bool minimumOneSampleBound{true};
  bool callerTimingTableExternal{true};
  bool allocationFree{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return baseRate == 32000U && sampleRateScaleBound &&
           minimumOneSampleBound && callerTimingTableExternal &&
           allocationFree && recurrenceExternal;
  }
};

struct Vsc32EffectTimingStepFrame {
  std::uint32_t baseStart{};
  std::uint32_t baseEnd{};
  std::uint32_t sampleRate{};
  std::uint32_t stepSamples{};
  std::uint32_t nextStart{};
  std::uint32_t nextEnd{};
  bool resolved{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (!resolved || sampleRate == 0U || baseEnd < baseStart ||
        nextStart < baseStart || nextEnd != nextStart + 1U ||
        stepSamples == 0U)
      return false;
    const auto delta = static_cast<std::uint64_t>(baseEnd - baseStart);
    const auto scaled =
        (delta * static_cast<std::uint64_t>(sampleRate)) /
        Vsc32EffectTimingStepContract::baseRate;
    const auto expected = scaled == 0U ? 1U : scaled;
    return expected <= std::numeric_limits<std::uint32_t>::max() &&
           stepSamples == static_cast<std::uint32_t>(expected) &&
           nextStart == baseStart + stepSamples;
  }
};

class Vsc32EffectTimingStep final {
public:
  [[nodiscard]] static constexpr Vsc32EffectTimingStepFrame resolve(
      const std::uint32_t baseStart, const std::uint32_t baseEnd,
      const std::uint32_t sampleRate) noexcept {
    if (sampleRate == 0U || baseEnd < baseStart) return {};
    const auto delta = static_cast<std::uint64_t>(baseEnd - baseStart);
    const auto scaled =
        (delta * static_cast<std::uint64_t>(sampleRate)) /
        Vsc32EffectTimingStepContract::baseRate;
    const auto step = scaled == 0U ? 1U : scaled;
    if (step > std::numeric_limits<std::uint32_t>::max() ||
        baseStart > std::numeric_limits<std::uint32_t>::max() - step ||
        baseStart + step == std::numeric_limits<std::uint32_t>::max())
      return {};
    const auto nextStart = baseStart + static_cast<std::uint32_t>(step);
    return {baseStart,
            baseEnd,
            sampleRate,
            static_cast<std::uint32_t>(step),
            nextStart,
            nextStart + 1U,
            true};
  }
};

// The apply routine advances each effect control ramp once per 25-sample
// renderer quantum.  Its caller supplies the current/target values; ADEL
// preserves the finite value domain and the recovered blockFrames/25 step
// without claiming the owner coefficient or audio recurrence.
struct Vsc32EffectRampStepContract {
  static constexpr std::uint32_t rendererQuantum = 25U;

  bool blockQuantumBound{true};
  bool floatStartTargetForwarded{true};
  bool finiteDomainBound{true};
  bool allocationFree{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return rendererQuantum == 25U && blockQuantumBound &&
           floatStartTargetForwarded && finiteDomainBound && allocationFree &&
           recurrenceExternal;
  }
};

struct Vsc32EffectRampStepFrame {
  float start{};
  float target{};
  float step{};
  std::uint32_t blockFrames{};
  std::uint32_t quantumCount{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    const auto geometry = Vsc32DelayRingGeometry::resolve(blockFrames);
    if (!resolved || !geometry.valid() || !std::isfinite(start) ||
        !std::isfinite(target) || !std::isfinite(step) || quantumCount == 0U)
      return false;
    const auto expected =
        (target - start) / static_cast<float>(quantumCount);
    return std::isfinite(expected) && step == expected &&
           quantumCount ==
               blockFrames / Vsc32EffectRampStepContract::rendererQuantum;
  }
};

class Vsc32EffectRampStep final {
public:
  [[nodiscard]] static Vsc32EffectRampStepFrame resolve(
      const float start, const float target,
      const std::uint32_t blockFrames) noexcept {
    const auto geometry = Vsc32DelayRingGeometry::resolve(blockFrames);
    if (!geometry.valid() || !std::isfinite(start) || !std::isfinite(target))
      return {};
    const auto quantumCount =
        blockFrames / Vsc32EffectRampStepContract::rendererQuantum;
    if (quantumCount == 0U) return {};
    const auto step =
        (target - start) / static_cast<float>(quantumCount);
    if (!std::isfinite(step)) return {};
    return {start, target, step, blockFrames, quantumCount, true};
  }
};

// FUN_001B2680 normalizes two raw controls with a threshold-to-unity branch
// and computes a third control as twice its normalized value.  The divisor and
// output scale are caller-owned constants, so this contract captures only the
// deterministic value transform and its finite-domain guards.
struct Vsc32EffectControlTargetContract {
  bool thresholdSaturationBound{true};
  bool doubledNormalizedControlBound{true};
  bool callerConstantsExternal{true};
  bool finiteDomainBound{true};
  bool allocationFree{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return thresholdSaturationBound && doubledNormalizedControlBound &&
           callerConstantsExternal && finiteDomainBound && allocationFree &&
           recurrenceExternal;
  }
};

struct Vsc32EffectControlTargetFrame {
  std::uint8_t rawValue{};
  std::uint8_t saturationThreshold{};
  float denominator{};
  float scale{};
  bool doubled{};
  bool saturated{};
  float normalized{};
  float target{};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    if (!resolved || rawValue >= 128U || saturationThreshold > 128U ||
        !std::isfinite(denominator) || denominator <= 0.0F ||
        !std::isfinite(scale) || !std::isfinite(normalized) ||
        !std::isfinite(target) ||
        saturated != (rawValue >= saturationThreshold))
      return false;
    const auto expectedNormalized =
        saturated ? 1.0F : static_cast<float>(rawValue) / denominator;
    const auto expectedTarget =
        expectedNormalized * scale * (doubled ? 2.0F : 1.0F);
    return normalized == expectedNormalized && target == expectedTarget;
  }
};

class Vsc32EffectControlTarget final {
public:
  [[nodiscard]] static Vsc32EffectControlTargetFrame resolve(
      const std::uint8_t rawValue, const std::uint8_t saturationThreshold,
      const float denominator, const float scale,
      const bool doubled = false) noexcept {
    if (rawValue >= 128U || saturationThreshold > 128U ||
        !std::isfinite(denominator) || denominator <= 0.0F ||
        !std::isfinite(scale))
      return {};
    const auto saturated = rawValue >= saturationThreshold;
    const auto normalized =
        saturated ? 1.0F : static_cast<float>(rawValue) / denominator;
    const auto target = normalized * scale * (doubled ? 2.0F : 1.0F);
    if (!std::isfinite(normalized) || !std::isfinite(target)) return {};
    return {rawValue,
            saturationThreshold,
            denominator,
            scale,
            doubled,
            saturated,
            normalized,
            target,
            true};
  }
};

struct Vsc32EffectSwitchFrame {
  bool reverbEnabled{true};
  bool chorusEnabled{true};
  bool delayEnabled{true};
  bool tvfEnabled{true};

  [[nodiscard]] constexpr bool valid() const noexcept { return true; }
};

class Vsc32EffectSwitchJoin final {
public:
  [[nodiscard]] static constexpr Vsc32EffectSwitchFrame resolve(
      const bool reverbEnabled, const bool chorusEnabled,
      const bool delayEnabled, const bool tvfEnabled) noexcept {
    return {reverbEnabled, chorusEnabled, delayEnabled, tvfEnabled};
  }
};

struct Vsc32EffectRoutingFrame {
  static constexpr std::uint8_t reverbBit = 1U << 0U;
  static constexpr std::uint8_t chorusBit = 1U << 1U;
  static constexpr std::uint8_t delayBit = 1U << 2U;

  std::uint8_t sendMask{};
  float reverbSend{};
  float chorusSend{};
  float delaySend{};
  bool tvfEnabled{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return sendMask < 8U && vsc32FiniteFloat(reverbSend) &&
           reverbSend >= 0.0F && reverbSend <= 1.0F &&
           vsc32FiniteFloat(chorusSend) && chorusSend >= 0.0F &&
           chorusSend <= 1.0F && vsc32FiniteFloat(delaySend) &&
           delaySend >= 0.0F && delaySend <= 1.0F;
  }
};

struct Vsc32EffectBusFrame {
  float dryLeft{};
  float dryRight{};
  float delay{};
  float reverb{};
  float chorus{};

  [[nodiscard]] bool valid() const noexcept {
    return std::isfinite(dryLeft) && std::isfinite(dryRight) &&
           std::isfinite(delay) && std::isfinite(reverb) &&
           std::isfinite(chorus);
  }
};

[[nodiscard]] inline Vsc32EffectRoutingFrame captureVsc32EffectRoutingFrame(
    const Vsc32RendererControlFrame& controls,
    const Vsc32GlobalControlFrame& global) noexcept {
  Vsc32EffectRoutingFrame result;
  if (!controls.valid() || !global.valid()) return result;
  const auto switches = Vsc32EffectSwitchJoin::resolve(
      global.reverbEnabled, global.chorusEnabled, global.delayEnabled,
      global.tvfEnabled);
  result.reverbSend = controls.reverbSend;
  result.chorusSend = controls.chorusSend;
  result.delaySend = controls.delaySend;
  result.tvfEnabled = switches.tvfEnabled;
  if (switches.reverbEnabled && result.reverbSend > 0.0F)
    result.sendMask |= Vsc32EffectRoutingFrame::reverbBit;
  if (switches.chorusEnabled && result.chorusSend > 0.0F)
    result.sendMask |= Vsc32EffectRoutingFrame::chorusBit;
  if (switches.delayEnabled && result.delaySend > 0.0F)
    result.sendMask |= Vsc32EffectRoutingFrame::delayBit;
  return result;
}

// Allocation-free bus join for one rendered voice.  This is the native
// boundary proved by the effect workspace evidence: dry stereo is accumulated
// independently, and each enabled send receives the corresponding channel
// contribution.  Algorithmic delay/chorus/reverb returns are intentionally
// not fabricated here.
class Vsc32EffectBusJoin final {
public:
  [[nodiscard]] static bool accumulate(
      const float left, const float right,
      const Vsc32EffectRoutingFrame& routing,
      Vsc32EffectBusFrame& buses) noexcept {
    if (!routing.valid() || !buses.valid() || !std::isfinite(left) ||
        !std::isfinite(right))
      return false;
    buses.dryLeft += left;
    buses.dryRight += right;
    if ((routing.sendMask & Vsc32EffectRoutingFrame::reverbBit) != 0U) {
      buses.reverb += (left + right) * 0.5F * routing.reverbSend;
    }
    if ((routing.sendMask & Vsc32EffectRoutingFrame::chorusBit) != 0U) {
      buses.chorus += (left + right) * 0.5F * routing.chorusSend;
    }
    if ((routing.sendMask & Vsc32EffectRoutingFrame::delayBit) != 0U) {
      buses.delay += (left + right) * 0.5F * routing.delaySend;
    }
    return buses.valid();
  }
};

// Final value-only effect output boundary.  The private delay/chorus/reverb
// recurrences remain external: a prepared/runtime effect implementation
// supplies the already-rendered stereo return frame, while this join applies
// the documented Performance-page gates and sums it with the independently
// accumulated dry buses.  No effect state, owner handle, or allocation crosses
// this ADEL boundary.
struct Vsc32EffectOutputJoinContract {
  bool dryStereoPreserved{true};
  bool stereoReturnsPreserved{true};
  bool switchGatesApplied{true};
  bool nonFiniteRejected{true};
  bool recurrenceExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return dryStereoPreserved && stereoReturnsPreserved &&
           switchGatesApplied && nonFiniteRejected && recurrenceExternal &&
           allocationFree;
  }
};

struct Vsc32EffectReturnFrame {
  float delayLeft{};
  float delayRight{};
  float reverbLeft{};
  float reverbRight{};
  float chorusLeft{};
  float chorusRight{};

  [[nodiscard]] bool valid() const noexcept {
    return std::isfinite(delayLeft) && std::isfinite(delayRight) &&
           std::isfinite(reverbLeft) && std::isfinite(reverbRight) &&
           std::isfinite(chorusLeft) && std::isfinite(chorusRight);
  }
};

struct Vsc32EffectOutputFrame {
  float left{};
  float right{};
  bool recurrenceExternal{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && recurrenceExternal && std::isfinite(left) &&
           std::isfinite(right);
  }
};

class Vsc32EffectOutputJoin final {
public:
  [[nodiscard]] static bool resolve(
      const Vsc32EffectBusFrame& buses,
      const Vsc32EffectSwitchFrame& switches,
      const Vsc32EffectReturnFrame& returns,
      Vsc32EffectOutputFrame& result) noexcept {
    result = {};
    if (!buses.valid() || !switches.valid() || !returns.valid()) return false;
    result.left = buses.dryLeft;
    result.right = buses.dryRight;
    if (switches.delayEnabled) {
      result.left += returns.delayLeft;
      result.right += returns.delayRight;
    }
    if (switches.reverbEnabled) {
      result.left += returns.reverbLeft;
      result.right += returns.reverbRight;
    }
    if (switches.chorusEnabled) {
      result.left += returns.chorusLeft;
      result.right += returns.chorusRight;
    }
    result.recurrenceExternal = true;
    result.resolved = true;
    return result.valid();
  }
};

// Fixed-capacity consumer for the effect output boundary.  A native renderer
// can prepare one dry/send bus frame per active voice, provide one shared
// Performance-page switch frame, and copy the resulting stereo values without
// allocating or retaining recurrence state on the audio thread.
struct Vsc32EffectOutputConsumerContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool recurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && fixedCapacity &&
           capacityBound && transactionalSync && allocationFree &&
           recurrenceExternal;
  }
};

class Vsc32EffectOutputConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32EffectOutputConsumerContract::nativeCapacity;
  static_assert(capacity == Vsc32VoiceAllocator::capacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32EffectBusFrame> buses,
      const Vsc32EffectSwitchFrame& switches,
      const std::span<const Vsc32EffectReturnFrame> returns) noexcept {
    if (buses.size() != returns.size() || buses.size() > capacity ||
        !switches.valid())
      return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < buses.size(); ++index) {
      if (!Vsc32EffectOutputJoin::resolve(
              buses[index], switches, returns[index], candidateFrames_[index]))
        return false;
    }
    frames_ = candidateFrames_;
    count_ = buses.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32EffectOutputFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32EffectOutputFrame, capacity> frames_{};
  std::array<Vsc32EffectOutputFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

[[nodiscard]] inline Vsc32GlobalControlFrame captureVsc32GlobalControlFrame(
    const MidiGlobalState& global,
    const Vsc32PerformanceSettings& performance = {}) noexcept {
  const auto normalize = [](const std::uint8_t value) constexpr noexcept {
    return static_cast<float>(value) / 127.0F;
  };
  const auto masterLevel = normalize(global.masterVolume);
  const auto rawMasterKeyShift = global.masterKeyShift;
  return {masterLevel * masterLevel,
          global.masterVolume,
          static_cast<float>(performance.volumePercent) / 100.0F,
          performance.volumePercent,
          normalize(global.masterPan),
          global.masterPan,
          Vsc32GlobalKeyShiftContract::clamp(rawMasterKeyShift),
          rawMasterKeyShift,
          global.universalMasterFineTune,
          global.universalMasterCoarseTune,
          performance.sampleRate,
          performance.maxPolyphony, performance.cpuLoadLimitPercent,
          performance.responseTenthsMs,
           performance.reverbEnabled, performance.chorusEnabled,
           performance.delayEnabled, performance.tvfEnabled,
           Vsc32GlobalTuningFrame::fromRaw(global.masterTune),
           Vsc32GlobalEffectParameterFrame{global.reverb, global.chorus,
                                           global.delay, global.eq},
           global.universalReverbParameters,
           global.universalChorusParameters};
}

// Allocation-free output-stage join for the global master controls.  It is
// intentionally value-only: the caller supplies a previously rendered stereo
// block and the immutable global frame selected at the relevant event
// boundary.  A centre pan is unity on both channels; moving toward either edge
// attenuates only the opposite channel.
class Vsc32RendererMixJoin final {
public:
  [[nodiscard]] static bool apply(
      const std::span<float> left, const std::span<float> right,
      const Vsc32GlobalControlFrame& frame) noexcept {
    if (left.size() != right.size() || !frame.valid()) return false;
    // Validate the complete input batch before touching either output span.
    // A malformed delegated sample must not leave an earlier prefix mixed.
    for (std::size_t index = 0U; index < left.size(); ++index)
      if (!std::isfinite(left[index]) || !std::isfinite(right[index]))
        return false;
    const auto masterGain = frame.masterVolumeGain *
        frame.performanceVolumeGain;
    const auto pan = std::clamp(frame.masterPanPosition, 0.0F, 1.0F);
    const auto leftBalance = pan > 0.5F ? 1.0F - (pan - 0.5F) * 2.0F : 1.0F;
    const auto rightBalance = pan < 0.5F ? pan * 2.0F : 1.0F;
    const auto leftGain = masterGain * leftBalance;
    const auto rightGain = masterGain * rightBalance;
    for (std::size_t index = 0U; index < left.size(); ++index) {
      left[index] *= leftGain;
      right[index] *= rightGain;
    }
    return true;
  }
};

// Render-block output transaction used by the adapter. Segment rendering is
// allowed to fail after an earlier segment has completed, so the realtime
// path stages the complete finite stereo block in preallocated storage and
// commits it only after every segment succeeds. This protects caller-owned
// output spans; it does not attempt to roll back delegated voice state.
class Vsc32RenderOutputTransaction final {
public:
  [[nodiscard]] static bool commit(
      const std::span<const float> stagedLeft,
      const std::span<const float> stagedRight,
      const std::span<float> outputLeft,
      const std::span<float> outputRight) noexcept {
    if (stagedLeft.size() != stagedRight.size() ||
        outputLeft.size() != outputRight.size() ||
        stagedLeft.size() != outputLeft.size())
      return false;
    for (std::size_t index = 0U; index < stagedLeft.size(); ++index) {
      if (!std::isfinite(stagedLeft[index]) ||
          !std::isfinite(stagedRight[index]))
        return false;
    }
    for (std::size_t index = 0U; index < stagedLeft.size(); ++index) {
      outputLeft[index] = stagedLeft[index];
      outputRight[index] = stagedRight[index];
    }
    return true;
  }
};

// Pointer-free drum-key handoff.  The selected map and reducer overrides are
// fully represented here; immutable catalog/sample resolution remains a
// prepared-model responsibility and is intentionally not implied by this
// projection.
struct Vsc32DrumKeyProjection {
  std::uint8_t sourcePort{};
  std::uint8_t channel{};
  std::uint8_t rhythmMap{};
  std::uint8_t note{};
  std::uint16_t overrideMask{};
  std::uint8_t playNote{};
  std::int8_t pitchCoarse{};
  std::uint8_t level{127};
  std::uint8_t assignGroup{};
  std::uint8_t pan{64};
  std::uint8_t reverbSend{127};
  std::uint8_t chorusSend{127};
  std::uint8_t delaySend{127};
  bool receiveNoteOff{};
  bool receiveNoteOn{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return sourcePort < midiPortCount && channel < midiChannelCount &&
           rhythmMap >= 1U && rhythmMap <= gsDrumMapCount && note < 128U &&
           playNote < 128U && level < 128U && assignGroup < 128U &&
           pan < 128U && reverbSend < 128U && chorusSend < 128U &&
           delaySend < 128U;
  }

  friend bool operator==(const Vsc32DrumKeyProjection&,
                         const Vsc32DrumKeyProjection&) = default;
};

enum class Vsc32DrumVoiceResolutionStatus : std::uint8_t {
  invalid,
  suppressed,
  resolved,
};

struct Vsc32DrumVoiceRequest {
  std::uint8_t sourcePort{};
  std::uint8_t channel{};
  std::uint8_t rhythmMap{};
  std::uint8_t sourceNote{};
  std::uint16_t overrideMask{};
  std::uint8_t playNote{};
  std::uint8_t velocity{};
  std::uint8_t assignGroup{};
  std::int16_t pitchCents{};
  float levelGain{};
  float reverbSend{};
  float chorusSend{};
  float delaySend{};
  std::uint8_t pan{64};

  [[nodiscard]] bool valid() const noexcept {
    return sourcePort < midiPortCount && channel < midiChannelCount &&
           rhythmMap >= 1U && rhythmMap <= gsDrumMapCount && sourceNote < 128U &&
           playNote < 128U && velocity >= 1U && assignGroup < 128U &&
           std::isfinite(levelGain) && levelGain >= 0.0F &&
           levelGain <= 1.0F && std::isfinite(reverbSend) &&
           reverbSend >= 0.0F && reverbSend <= 1.0F &&
           std::isfinite(chorusSend) && chorusSend >= 0.0F &&
           chorusSend <= 1.0F && std::isfinite(delaySend) &&
           delaySend >= 0.0F && delaySend <= 1.0F && pan < 128U;
  }
};

struct Vsc32DrumVoiceResolutionResult {
  Vsc32DrumVoiceResolutionStatus status{
      Vsc32DrumVoiceResolutionStatus::invalid};
  Vsc32DrumVoiceRequest request{};

  [[nodiscard]] bool valid() const noexcept {
    return status == Vsc32DrumVoiceResolutionStatus::invalid ||
           status == Vsc32DrumVoiceResolutionStatus::suppressed ||
           (status == Vsc32DrumVoiceResolutionStatus::resolved &&
            request.valid());
  }
};

class Vsc32DrumVoiceResolver final {
public:
  [[nodiscard]] static Vsc32DrumVoiceResolutionResult resolve(
      const Vsc32DrumKeyProjection& key,
      const std::uint8_t velocity) noexcept {
    Vsc32DrumVoiceResolutionResult result;
    if (!key.valid() || velocity == 0U) return result;
    if (!key.receiveNoteOn) {
      result.status = Vsc32DrumVoiceResolutionStatus::suppressed;
      return result;
    }
    result.request = {key.sourcePort,
                      key.channel,
                      key.rhythmMap,
                      key.note,
                      key.overrideMask,
                      key.playNote,
                      velocity,
                      key.assignGroup,
                      static_cast<std::int16_t>(key.pitchCoarse) * 100,
                      static_cast<float>(key.level) / 127.0F *
                          static_cast<float>(velocity) / 127.0F,
                      static_cast<float>(key.reverbSend) / 127.0F,
                      static_cast<float>(key.chorusSend) / 127.0F,
                      static_cast<float>(key.delaySend) / 127.0F,
                      key.pan};
    result.status = Vsc32DrumVoiceResolutionStatus::resolved;
    return result;
  }
};

// Drum renderer handoff keeps the resolved key request and global effect
// switches together while deliberately deferring waveform lookup and private
// drum DSP to the prepared owner renderer.
struct Vsc32DrumRendererJoinContract {
  bool keyResolutionBound{true};
  bool overrideMaskPreserved{true};
  bool globalEffectSwitchesBound{true};
  bool universalParameterValuesForwarded{true};
  bool suppressedStatusPreserved{true};
  bool ownerWaveformExternal{true};
  bool audioJoinDeferred{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return keyResolutionBound && overrideMaskPreserved &&
           globalEffectSwitchesBound && universalParameterValuesForwarded &&
           suppressedStatusPreserved && ownerWaveformExternal &&
           audioJoinDeferred && allocationFree;
  }
};

struct Vsc32DrumRendererFrame {
  Vsc32DrumVoiceResolutionStatus status{
      Vsc32DrumVoiceResolutionStatus::invalid};
  Vsc32DrumVoiceRequest request{};
  Vsc32EffectSwitchFrame effectSwitches{};
  std::array<std::uint8_t, 2> universalReverbParameters{};
  std::array<std::uint8_t, 5> universalChorusParameters{};
  bool ready{};
  bool audioJoinDeferred{true};

  [[nodiscard]] bool valid() const noexcept {
    if (!audioJoinDeferred || !effectSwitches.valid() ||
        !std::all_of(universalReverbParameters.begin(),
                     universalReverbParameters.end(),
                     [](const std::uint8_t value) { return value < 128U; }) ||
        !std::all_of(universalChorusParameters.begin(),
                     universalChorusParameters.end(),
                     [](const std::uint8_t value) { return value < 128U; }) ||
        static_cast<std::uint8_t>(status) >
            static_cast<std::uint8_t>(Vsc32DrumVoiceResolutionStatus::resolved))
      return false;
    if (status == Vsc32DrumVoiceResolutionStatus::resolved)
      return ready && request.valid();
    return !ready;
  }
};

class Vsc32DrumRendererJoin final {
public:
  [[nodiscard]] static Vsc32DrumRendererFrame resolve(
      const Vsc32DrumVoiceResolutionResult& voice,
      const Vsc32GlobalControlFrame& global) noexcept {
    Vsc32DrumRendererFrame result;
    if (!voice.valid() || !global.valid()) return result;
    result.status = voice.status;
    result.request = voice.request;
    result.effectSwitches = Vsc32EffectSwitchJoin::resolve(
        global.reverbEnabled, global.chorusEnabled, global.delayEnabled,
        global.tvfEnabled);
    result.universalReverbParameters = global.universalReverbParameters;
    result.universalChorusParameters = global.universalChorusParameters;
    result.ready = voice.status == Vsc32DrumVoiceResolutionStatus::resolved;
    return result;
  }
};

// Fixed value-only drum handoff.  Resolved and suppressed note statuses are
// retained for a native consumer; waveform lookup and private drum DSP remain
// explicitly outside this boundary.
struct Vsc32DrumVoiceValueContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool resolvedRequestForwarded{true};
  bool overrideMaskPreserved{true};
  bool effectSwitchesPreserved{true};
  bool suppressedStatusPreserved{true};
  bool sampleOffsetsForwarded{true};
  bool offsetOrderGuarded{true};
  bool ownerWaveformExternal{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool capacityBound{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity &&
           resolvedRequestForwarded && overrideMaskPreserved &&
           effectSwitchesPreserved && suppressedStatusPreserved &&
           sampleOffsetsForwarded && offsetOrderGuarded &&
           ownerWaveformExternal && transactionalSync && allocationFree &&
           capacityBound;
  }
};

struct Vsc32DrumVoiceValueFrame {
  Vsc32DrumRendererFrame renderer{};
  std::uint32_t sampleOffset{};
  bool ownerWaveformExternal{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && renderer.valid() &&
           renderer.status != Vsc32DrumVoiceResolutionStatus::invalid &&
           ownerWaveformExternal;
  }
};

class Vsc32DrumVoiceValueJoin final {
public:
  [[nodiscard]] static Vsc32DrumVoiceValueFrame resolve(
      const Vsc32DrumVoiceResolutionResult& voice,
      const Vsc32GlobalControlFrame& global,
      const std::uint32_t sampleOffset = 0U) noexcept {
    Vsc32DrumVoiceValueFrame result;
    const auto renderer = Vsc32DrumRendererJoin::resolve(voice, global);
    if (!renderer.valid() ||
        renderer.status == Vsc32DrumVoiceResolutionStatus::invalid)
      return result;
    result.renderer = renderer;
    result.sampleOffset = sampleOffset;
    result.ownerWaveformExternal = true;
    result.resolved = true;
    return result;
  }
};

class Vsc32DrumVoiceValueConsumer final {
public:
  static constexpr std::size_t capacity = Vsc32VoiceAllocator::capacity;
  static_assert(capacity == Vsc32DrumVoiceValueContract::nativeCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32DrumVoiceValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < frames.size(); ++index) {
      if (!frames[index].valid()) return false;
      if (!first && frames[index].sampleOffset < previousOffset) return false;
      previousOffset = frames[index].sampleOffset;
      first = false;
    }
    frames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      frames_[index] = frames[index];
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32DrumVoiceValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32DrumVoiceValueFrame, capacity> frames_{};
  std::size_t count_{};
};

// Native value-only drum sample-to-bus boundary.  A prepared caller supplies
// one finite mono sample; this join applies the recovered level/pan and
// normalized effect sends while preserving suppression and owner-waveform
// boundaries.  It does not claim catalog lookup or private drum DSP parity.
struct Vsc32DrumAudioJoinContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool levelGainApplied{true};
  bool panBalanceApplied{true};
  bool effectRoutingApplied{true};
  bool suppressedStatusRejected{true};
  bool nonFiniteRejected{true};
  bool sampleOffsetsForwarded{true};
  bool offsetOrderGuarded{true};
  bool ownerWaveformExternal{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool fixedCapacity{true};
  bool capacityBound{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity &&
           levelGainApplied && panBalanceApplied && effectRoutingApplied &&
           suppressedStatusRejected && nonFiniteRejected &&
           sampleOffsetsForwarded && offsetOrderGuarded &&
           ownerWaveformExternal && transactionalSync && allocationFree &&
           fixedCapacity &&
           capacityBound;
  }
};

struct Vsc32DrumAudioJoinFrame {
  Vsc32EffectBusFrame buses{};
  float dryLeft{};
  float dryRight{};
  std::uint32_t sampleOffset{};
  bool ownerWaveformExternal{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && buses.valid() && std::isfinite(dryLeft) &&
           std::isfinite(dryRight) && ownerWaveformExternal;
  }
};

class Vsc32DrumAudioJoin final {
public:
  [[nodiscard]] static bool resolve(
      const float monoSample, const Vsc32DrumVoiceValueFrame& voice,
      Vsc32DrumAudioJoinFrame& result) noexcept {
    result = {};
    if (!voice.valid() ||
        voice.renderer.status != Vsc32DrumVoiceResolutionStatus::resolved ||
        !voice.renderer.ready || !std::isfinite(monoSample))
      return false;
    const auto& request = voice.renderer.request;
    const auto pan = static_cast<float>(request.pan) / 127.0F;
    const auto leftBalance = pan > 0.5F ? 1.0F - (pan - 0.5F) * 2.0F : 1.0F;
    const auto rightBalance = pan < 0.5F ? pan * 2.0F : 1.0F;
    result.dryLeft = monoSample * request.levelGain * leftBalance;
    result.dryRight = monoSample * request.levelGain * rightBalance;
    result.sampleOffset = voice.sampleOffset;
    Vsc32EffectRoutingFrame routing;
    routing.reverbSend = request.reverbSend;
    routing.chorusSend = request.chorusSend;
    routing.delaySend = request.delaySend;
    if (voice.renderer.effectSwitches.reverbEnabled &&
        routing.reverbSend > 0.0F)
      routing.sendMask |= Vsc32EffectRoutingFrame::reverbBit;
    if (voice.renderer.effectSwitches.chorusEnabled &&
        routing.chorusSend > 0.0F)
      routing.sendMask |= Vsc32EffectRoutingFrame::chorusBit;
    if (voice.renderer.effectSwitches.delayEnabled && routing.delaySend > 0.0F)
      routing.sendMask |= Vsc32EffectRoutingFrame::delayBit;
    routing.tvfEnabled = voice.renderer.effectSwitches.tvfEnabled;
    if (!Vsc32EffectBusJoin::accumulate(result.dryLeft, result.dryRight,
                                         routing, result.buses)) {
      result = {};
      return false;
    }
    result.ownerWaveformExternal = true;
    result.resolved = true;
    return result.valid();
  }
};

// Fixed-capacity consumer for resolved drum audio values. Suppressed frames
// are intentionally rejected here; they remain visible through the value
// consumer but cannot produce an audio contribution.
class Vsc32DrumAudioJoinConsumer final {
public:
  static constexpr std::size_t capacity = Vsc32DrumVoiceValueConsumer::capacity;
  static_assert(capacity == Vsc32DrumAudioJoinContract::nativeCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32DrumVoiceValueFrame> voices,
      const std::span<const float> samples) noexcept {
    if (voices.size() != samples.size() || voices.size() > capacity) return false;
    candidateFrames_.fill({});
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < voices.size(); ++index) {
      if (!first && voices[index].sampleOffset < previousOffset) return false;
      if (!Vsc32DrumAudioJoin::resolve(samples[index], voices[index],
                                        candidateFrames_[index]))
        return false;
      previousOffset = voices[index].sampleOffset;
      first = false;
    }
    frames_ = candidateFrames_;
    count_ = voices.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32DrumAudioJoinFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32DrumAudioJoinFrame, capacity> frames_{};
  std::array<Vsc32DrumAudioJoinFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

[[nodiscard]] inline Vsc32DrumKeyProjection captureVsc32DrumKeyProjection(
    const GsDeviceState& state, const std::size_t sourcePort,
    const std::size_t channel, const std::size_t note) noexcept {
  Vsc32DrumKeyProjection result;
  if (sourcePort >= midiPortCount || channel >= midiChannelCount ||
      note >= gsDrumKeyCount)
    return result;
  const auto& part = state.part(sourcePort, channel);
  if (!part.drumPart()) return result;
  const auto map = static_cast<std::size_t>(part.rhythmMap - 1U);
  const auto module = state.system().mode == GsSystemMode::singleModule
      ? 0U
      : sourcePort;
  const auto& key = state.module(module).drumMaps[map].keys[note];
  result.sourcePort = static_cast<std::uint8_t>(sourcePort);
  result.channel = static_cast<std::uint8_t>(channel);
  result.rhythmMap = part.rhythmMap;
  result.note = static_cast<std::uint8_t>(note);
  result.overrideMask = key.overrideMask;
  result.playNote = key.playNote;
  result.pitchCoarse = key.pitchCoarse;
  result.level = key.level;
  result.assignGroup = key.assignGroup;
  result.pan = key.pan;
  result.reverbSend = key.reverbSend;
  result.chorusSend = key.chorusSend;
  result.delaySend = key.delaySend;
  result.receiveNoteOff = key.receiveNoteOff;
  result.receiveNoteOn = key.receiveNoteOn;
  return result;
}

[[nodiscard]] inline bool vsc32ProjectionAcceptsMidi1(
    const RenderEvent& event,
    const Vsc32PartRenderProjection& projection) noexcept {
  if (event.type != EventType::midi1 || event.midiSize > event.midi.size() ||
      !Vsc32Midi1MessageContract::valid(
          std::span<const std::uint8_t>{event.midi}.first(event.midiSize)))
    return false;
  const auto status = event.midi[0];
  if (status < 0x80U || status >= 0xf0U) return false;
  const auto bitEnabled = [&projection](const MidiReceiveMask mask) noexcept {
    return (projection.receiveMaskBits &
            (std::uint32_t{1} << static_cast<std::uint8_t>(mask))) != 0U;
  };
  const auto command = static_cast<std::uint8_t>(status & 0xf0U);
  if (command == 0x80U || command == 0x90U || command == 0xa0U)
    return bitEnabled(MidiReceiveMask::notes);
  if (command == 0xc0U)
    return bitEnabled(MidiReceiveMask::programChange);
  if (command == 0xd0U)
    return bitEnabled(MidiReceiveMask::channelPressure);
  if (command == 0xe0U)
    return bitEnabled(MidiReceiveMask::pitchBend);
  if (command != 0xb0U || event.midiSize < 2U)
    return bitEnabled(MidiReceiveMask::controlChange);
  if (!bitEnabled(MidiReceiveMask::controlChange)) return false;
  switch (event.midi[1]) {
    case 0: return bitEnabled(MidiReceiveMask::bankSelect);
    case 1: return bitEnabled(MidiReceiveMask::modulation);
    case 5:
    case 65: return bitEnabled(MidiReceiveMask::portamento);
    case 6:
    case 38: return bitEnabled(MidiReceiveMask::dataEntry);
    case 7: return bitEnabled(MidiReceiveMask::volume);
    case 10: return bitEnabled(MidiReceiveMask::pan);
    case 11: return bitEnabled(MidiReceiveMask::expression);
    case 32: return bitEnabled(MidiReceiveMask::bankSelectLsb);
    case 64:
    case 67: return bitEnabled(MidiReceiveMask::holdPedal);
    case 66: return bitEnabled(MidiReceiveMask::sostenuto);
    case 84: return bitEnabled(MidiReceiveMask::portamentoControl);
    case 91:
    case 93:
    case 94: return bitEnabled(MidiReceiveMask::effectSends);
    case 98:
    case 99: return bitEnabled(MidiReceiveMask::nrpn);
    case 100:
    case 101: return bitEnabled(MidiReceiveMask::rpn);
    case 120:
    case 123:
    case 124:
    case 125:
    case 126:
    case 127: return bitEnabled(MidiReceiveMask::channelMode);
    default: return true;
  }
}

// GS receive-channel routing is a many-to-one/many-to-many value mapping:
// one incoming MIDI channel may address every part whose receive channel and
// source-port gate match. Keep that routing as a bounded bit mask so the
// realtime lifecycle consumer can fan out without retaining reducer handles
// or allocating. The incoming channel remains protocol identity; each set bit
// is the concrete receiving part channel used by voice state.
struct Vsc32ReceiveChannelRouteContract {
  static constexpr std::uint16_t targetMaskBits = 16U;

  bool receiveChannelMatched{true};
  bool receiveChannelOffSupported{true};
  bool channelModeApplied{true};
  bool sourcePortGateApplied{true};
  bool receiveMaskApplied{true};
  bool keyboardRangeApplied{true};
  bool boundedTargetMask{true};
  bool reducerModeMatch{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return targetMaskBits == midiChannelCount && receiveChannelMatched &&
           receiveChannelOffSupported &&
           channelModeApplied &&
           sourcePortGateApplied && receiveMaskApplied && keyboardRangeApplied &&
           boundedTargetMask && reducerModeMatch &&
           allocationFree;
  }
};

struct Vsc32ReceiveChannelRouteFrame {
  std::uint8_t sourcePort{};
  std::uint8_t sourceChannel{};
  std::uint16_t targetMask{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return sourcePort < midiPortCount && sourceChannel < midiChannelCount &&
           (targetMask & static_cast<std::uint16_t>(
               ~((std::uint32_t{1} << midiChannelCount) - 1U))) == 0U;
  }

  [[nodiscard]] constexpr bool targets(
      const std::size_t channel) const noexcept {
    return channel < midiChannelCount &&
           (targetMask & (std::uint16_t{1} << channel)) != 0U;
  }

  [[nodiscard]] constexpr bool empty() const noexcept {
    return targetMask == 0U;
  }
};

class Vsc32ProgramDelegationGuard final {
 public:
  [[nodiscard]] static bool targetAccepted(
      const Vsc32ProgramDelegationContract& contract,
      const Vsc32PartRenderProjection& projection) noexcept {
    if (!contract.valid() || !projection.valid()) return false;
    if (!projection.drumPart) return true;
    const auto bankSelectEnabled =
        (projection.receiveMaskBits &
         (std::uint32_t{1} <<
          static_cast<std::uint8_t>(MidiReceiveMask::bankSelect))) != 0U;
    const auto effectiveBankMsb =
        bankSelectEnabled ? projection.pendingBankMsb : 0U;
    const auto effectiveBank =
        static_cast<std::uint32_t>(effectiveBankMsb) * 128U;
    return effectiveBank < Vsc32ProgramResolutionContract::drumBankExclusionStart;
  }

  // Remove only targets whose post-reducer state rejects the Program Change.
  // The incoming event and route source identity remain unchanged for
  // diagnostics; the returned mask is the exact delegate fan-out.
  static void filter(
      const Vsc32ProgramDelegationContract& contract,
      const GsDeviceState& state, const std::size_t sourcePort,
      const std::uint8_t command, Vsc32ReceiveChannelRouteFrame& route) noexcept {
    if (!contract.valid() || sourcePort >= midiPortCount || command != 0xc0U ||
        !route.valid() || route.sourcePort != sourcePort)
      return;
    for (std::size_t target = 0U; target < midiChannelCount; ++target) {
      if (!route.targets(target)) continue;
      const auto projection =
          captureVsc32PartProjection(state.part(sourcePort, target));
      if (!targetAccepted(contract, projection))
        route.targetMask &= static_cast<std::uint16_t>(
            ~(std::uint16_t{1} << target));
    }
  }
};

class Vsc32ReceiveChannelRouter final {
public:
  [[nodiscard]] static Vsc32ReceiveChannelRouteFrame resolve(
      const GsDeviceState& state, const std::size_t sourcePort,
      const std::size_t sourceChannel, const RenderEvent& event) noexcept {
    Vsc32ReceiveChannelRouteFrame result;
    if (sourcePort >= midiPortCount || sourceChannel >= midiChannelCount ||
        event.sourcePort != sourcePort ||
        !vsc32ReceiveRouteEventShapeValid(event))
      return result;
    result.sourcePort = static_cast<std::uint8_t>(sourcePort);
    result.sourceChannel = static_cast<std::uint8_t>(sourceChannel);
    for (std::size_t target = 0U; target < midiChannelCount; ++target) {
      const auto partIndex = sourcePort * midiChannelCount + target;
      if (state.system().channelMessageRxPort[partIndex] != sourcePort)
        continue;
      const auto& part = state.part(sourcePort, target);
      if (part.receiveChannel == midiReceiveChannelOff) continue;
      const auto omni = part.channelMode == MidiChannelMode::omniOn;
      if (!omni && part.receiveChannel != sourceChannel) continue;
      const auto projection = captureVsc32PartProjection(part);
      if (!vsc32ProjectionAcceptsMidi1(event, projection)) continue;
      // Keyboard range gates note-on generation for the receiving part. Note
      // offs remain routable even after a range change so active voices can
      // terminate normally instead of being stranded in the allocator.
      const auto command = static_cast<std::uint8_t>(event.midi[0] & 0xf0U);
      if (command == 0x90U && event.midi[2] != 0U &&
          (event.midi[1] < part.keyboardRangeLow ||
           event.midi[1] > part.keyboardRangeHigh))
        continue;
      result.targetMask |= static_cast<std::uint16_t>(1U << target);
    }
    return result;
  }

private:
  [[nodiscard]] static bool vsc32ReceiveRouteEventShapeValid(
      const RenderEvent& event) noexcept {
    return event.type == EventType::midi1 &&
           event.midiSize <= event.midi.size() &&
           Vsc32Midi1MessageContract::valid(
               std::span<const std::uint8_t>{event.midi}.first(
                   event.midiSize));
  }
};

// The adapter consumes the bounded route mask at the ADEL-to-delegate
// boundary.  Materialization is deliberately a pure fixed-storage operation:
// it fans one validated MIDI-1 event out to the selected receiving channels,
// rewrites each status nibble, and makes the event offset segment-relative.
// No reducer state or owner handle crosses this boundary.
struct Vsc32DelegatedEventRoutingContract {
  static constexpr std::size_t maximumFanout = midiChannelCount;

  bool sourcePortBound{true};
  bool targetMaskConsumed{true};
  bool statusChannelRewritten{true};
  bool segmentOffsetMaterialized{true};
  bool boundedFanout{true};
  bool sysexExcluded{true};
  bool omniOnNormalizedToAllNotesOff{true};
  bool omniOffNormalizedToAllNotesOff{true};
  bool monoPolyNormalizedToAllSoundsOff{true};
  bool bankSelectLsbNormalizedToZero{true};
  bool drumNoteTargetsExcluded{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return maximumFanout == midiChannelCount && sourcePortBound &&
           targetMaskConsumed && statusChannelRewritten &&
            segmentOffsetMaterialized && boundedFanout && sysexExcluded &&
            omniOnNormalizedToAllNotesOff && omniOffNormalizedToAllNotesOff &&
            monoPolyNormalizedToAllSoundsOff && bankSelectLsbNormalizedToZero &&
            drumNoteTargetsExcluded && allocationFree;
  }
};

// The current VSC32 audible delegate is melodic-only: drum notes are retained
// as typed value frames for a future owner-backed renderer, but must not be
// sent through the melodic delegate.  Filter only note messages; controller,
// program, and reset traffic still reaches every selected receiving target.
class Vsc32DrumDelegateRoutingGuard final {
public:
  static void filter(
      const GsDeviceState& state, const std::size_t sourcePort,
      const RenderEvent& event, Vsc32ReceiveChannelRouteFrame& route) noexcept {
    if (!Vsc32DelegatedEventRoutingContract{}.valid() ||
        sourcePort >= midiPortCount || event.type != EventType::midi1 ||
        event.sourcePort != sourcePort || event.midiSize < 2U ||
        event.midiSize > event.midi.size() ||
        !Vsc32Midi1MessageContract::valid(
            std::span<const std::uint8_t>{event.midi}.first(event.midiSize)) ||
        !route.valid() || route.sourcePort != sourcePort || route.empty())
      return;
    const auto command = static_cast<std::uint8_t>(event.midi[0] & 0xf0U);
    if (command != 0x80U && command != 0x90U) return;
    for (std::size_t target = 0U; target < midiChannelCount; ++target) {
      if (!route.targets(target)) continue;
      if (!captureVsc32PartProjection(state.part(sourcePort, target)).drumPart)
        continue;
      route.targetMask &= static_cast<std::uint16_t>(
          ~(std::uint16_t{1} << target));
    }
  }
};

class Vsc32DelegatedEventRouter final {
public:
  [[nodiscard]] static bool materialize(
      const RenderEvent& event, const Vsc32ReceiveChannelRouteFrame route,
      const std::uint32_t segmentStart, const std::span<RenderEvent> output,
      std::size_t& count) noexcept {
    if (!Vsc32DelegatedEventRoutingContract{}.valid() ||
        event.type != EventType::midi1 || event.sourcePort >= midiPortCount ||
        event.midiSize == 0U || event.midiSize > event.midi.size() ||
        !Vsc32Midi1MessageContract::valid(
            std::span<const std::uint8_t>{event.midi}.first(event.midiSize)) ||
        !route.valid() || route.empty() || route.sourcePort != event.sourcePort ||
        route.sourceChannel != static_cast<std::uint8_t>(event.midi[0] & 0x0fU) ||
        segmentStart > event.sampleOffset || count > output.size())
      return false;

    std::size_t fanout{};
    for (std::size_t target = 0U; target < midiChannelCount; ++target)
      if (route.targets(target)) ++fanout;
    if (fanout == 0U || fanout > Vsc32DelegatedEventRoutingContract::maximumFanout ||
        fanout > output.size() - count)
      return false;

    for (std::size_t target = 0U; target < midiChannelCount; ++target) {
      if (!route.targets(target)) continue;
      auto& routed = output[count++];
      routed = event;
      routed.sampleOffset = event.sampleOffset - segmentStart;
      routed.midi[0] = static_cast<std::uint8_t>(
          (routed.midi[0] & 0xf0U) | target);
      if ((routed.midi[0] & 0xf0U) == 0xb0U) {
        // VSC handles Bank Select LSB as 00H regardless of the received wire
        // value. Keep the caller's event untouched while normalizing the
        // delegated copy to match the reducer's effective selection state.
        if (routed.midi[1] == 32U) routed.midi[2] = 0U;
        // VSC documents CC124/125 as All Notes Off and CC126/127 as All
        // Sounds Off plus a mode change. Normalize only the delegated MIDI-1
        // representation; the original wire event remains in the timeline.
        if (routed.midi[1] == 124U || routed.midi[1] == 125U)
          routed.midi[1] = 123U;
        else if (routed.midi[1] == 126U || routed.midi[1] == 127U)
          routed.midi[1] = 120U;
        if (routed.midi[1] == 123U || routed.midi[1] == 120U)
          routed.midi[2] = 0U;
      }
    }
    return true;
  }
};

enum class Vsc32ChannelModeAction : std::uint8_t {
  invalid,
  allSoundOff,
  resetControllers,
  localControl,
  allNotesOff,
  omniOff,
  omniOn,
  mono,
  poly,
};

struct Vsc32ChannelModeJoinContract {
  static constexpr std::uint8_t firstController = 120U;
  static constexpr std::uint8_t lastController = 127U;
  bool allSoundOff{true};
  bool resetControllers{true};
  bool localControl{true};
  bool allNotesOff{true};
  bool omniModes{true};
  bool monoPolyModes{true};
  bool modeValuePreserved{true};
  bool monoVoiceCountForwarded{true};
  bool monoVoiceCountDomainValidated{true};
  bool monoVoiceCountEnforced{true};
  bool sourcePortBound{true};
  bool sourceChannelBound{true};
  bool receiveMaskApplied{true};
  bool allocationFree{true};
  bool resetControllersReleasesPedalCaptures{true};
  // VSC's manual differs from generic MIDI mode semantics: CC125 performs
  // All Notes Off and leaves the channel in Omni Off; it is not a broadcast
  // mode switch.
  bool omniOnActsAsAllNotesOff{true};
  bool omniOnLeavesModeUnchanged{true};
  bool omniOffActsAsAllNotesOff{true};
  bool monoPolyActAsAllSoundsOff{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return firstController == 120U && lastController == 127U &&
           allSoundOff && resetControllers && localControl && allNotesOff &&
           omniModes && monoPolyModes && modeValuePreserved &&
           monoVoiceCountForwarded && monoVoiceCountDomainValidated &&
           monoVoiceCountEnforced &&
           sourcePortBound && sourceChannelBound &&
           receiveMaskApplied && allocationFree &&
             resetControllersReleasesPedalCaptures && omniOnActsAsAllNotesOff &&
             omniOnLeavesModeUnchanged && omniOffActsAsAllNotesOff &&
             monoPolyActAsAllSoundsOff;
  }
};

struct Vsc32ChannelModeJoinResult {
  Vsc32ChannelModeAction action{Vsc32ChannelModeAction::invalid};
  Vsc32ChannelModeAction effectiveAction{Vsc32ChannelModeAction::invalid};
  std::uint8_t sourcePort{};
  std::uint8_t sourceChannel{};
  std::uint8_t value{};
  bool accepted{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto expectedEffective = [](const Vsc32ChannelModeAction requested)
        constexpr noexcept {
      switch (requested) {
        case Vsc32ChannelModeAction::omniOff:
        case Vsc32ChannelModeAction::omniOn:
          return Vsc32ChannelModeAction::allNotesOff;
        case Vsc32ChannelModeAction::mono:
        case Vsc32ChannelModeAction::poly:
          return Vsc32ChannelModeAction::allSoundOff;
        default:
          return requested;
      }
    };
    return action != Vsc32ChannelModeAction::invalid &&
            effectiveAction != Vsc32ChannelModeAction::invalid &&
            static_cast<std::uint8_t>(action) <=
                static_cast<std::uint8_t>(Vsc32ChannelModeAction::poly) &&
            static_cast<std::uint8_t>(effectiveAction) <=
                static_cast<std::uint8_t>(Vsc32ChannelModeAction::poly) &&
           sourcePort < midiPortCount && sourceChannel < midiChannelCount &&
           value < 128U &&
            ((action != Vsc32ChannelModeAction::mono) ||
             value <= midiChannelCount) &&
            effectiveAction == expectedEffective(action);
  }
};

class Vsc32ChannelModeJoin final {
public:
  [[nodiscard]] static Vsc32ChannelModeJoinResult resolve(
      const RenderEvent& event,
      const Vsc32PartRenderProjection& projection) noexcept {
    Vsc32ChannelModeJoinResult result;
    if (event.type != EventType::midi1 || !projection.valid() ||
        event.midiSize > event.midi.size() ||
        !Vsc32Midi1MessageContract::valid(
            std::span<const std::uint8_t>{event.midi}.first(event.midiSize)) ||
        (event.midi[0] & 0xf0U) != 0xb0U ||
        event.midi[1] < Vsc32ChannelModeJoinContract::firstController ||
        event.midi[1] > Vsc32ChannelModeJoinContract::lastController)
      return result;
    switch (event.midi[1]) {
      case 120U: result.action = Vsc32ChannelModeAction::allSoundOff; break;
      case 121U: result.action = Vsc32ChannelModeAction::resetControllers; break;
      case 122U: result.action = Vsc32ChannelModeAction::localControl; break;
      case 123U: result.action = Vsc32ChannelModeAction::allNotesOff; break;
      case 124U: result.action = Vsc32ChannelModeAction::omniOff; break;
      case 125U: result.action = Vsc32ChannelModeAction::omniOn; break;
      case 126U: result.action = Vsc32ChannelModeAction::mono; break;
      case 127U: result.action = Vsc32ChannelModeAction::poly; break;
      default: return {};
    }
    result.effectiveAction = result.action;
    if (result.action == Vsc32ChannelModeAction::omniOff ||
        result.action == Vsc32ChannelModeAction::omniOn)
      result.effectiveAction = Vsc32ChannelModeAction::allNotesOff;
    else if (result.action == Vsc32ChannelModeAction::mono ||
             result.action == Vsc32ChannelModeAction::poly)
      result.effectiveAction = Vsc32ChannelModeAction::allSoundOff;
    if (event.sourcePort >= midiPortCount) return {};
    result.sourcePort = event.sourcePort;
    result.sourceChannel = static_cast<std::uint8_t>(event.midi[0] & 0x0fU);
    result.value = event.midi[2];
    result.accepted = vsc32ProjectionAcceptsMidi1(event, projection);
    return result;
  }
};

enum class Vsc32PedalAction : std::uint8_t {
  invalid,
  holdOn,
  holdOff,
  sostenutoOn,
  sostenutoOff,
  softOn,
  softOff,
  portamentoOn,
  portamentoOff,
  portamentoTime,
  portamentoControl,
};

struct Vsc32PedalJoinContract {
  bool hold{true};
  bool sostenuto{true};
  bool soft{true};
  bool portamento{true};
  bool receiveMaskApplied{true};
  // Hold and Sostenuto captures are independent; releasing either one must
  // not release a voice while the other capture remains active.
  bool simultaneousCaptureOrdering{true};
  bool sourcePortBound{true};
  bool sourceChannelBound{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return hold && sostenuto && soft && portamento && receiveMaskApplied &&
           simultaneousCaptureOrdering && sourcePortBound &&
           sourceChannelBound && allocationFree;
  }
};

struct Vsc32PedalJoinResult {
  Vsc32PedalAction action{Vsc32PedalAction::invalid};
  std::uint8_t sourcePort{};
  std::uint8_t sourceChannel{};
  std::uint8_t value{};
  bool accepted{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return action != Vsc32PedalAction::invalid &&
           static_cast<std::uint8_t>(action) <=
               static_cast<std::uint8_t>(Vsc32PedalAction::portamentoControl) &&
           sourcePort < midiPortCount && sourceChannel < midiChannelCount &&
           value < 128U;
  }
};

class Vsc32PedalJoin final {
public:
  [[nodiscard]] static Vsc32PedalJoinResult resolve(
      const RenderEvent& event,
      const Vsc32PartRenderProjection& projection) noexcept {
    Vsc32PedalJoinResult result;
    if (event.type != EventType::midi1 || !projection.valid() ||
        event.midiSize > event.midi.size() ||
        !Vsc32Midi1MessageContract::valid(
            std::span<const std::uint8_t>{event.midi}.first(event.midiSize)) ||
        (event.midi[0] & 0xf0U) != 0xb0U)
      return result;
    switch (event.midi[1]) {
      case 64U:
        result.action = event.midi[2] >= 64U
            ? Vsc32PedalAction::holdOn : Vsc32PedalAction::holdOff;
        break;
      case 66U:
        result.action = event.midi[2] >= 64U
            ? Vsc32PedalAction::sostenutoOn
            : Vsc32PedalAction::sostenutoOff;
        break;
      case 67U:
        result.action = event.midi[2] >= 64U
            ? Vsc32PedalAction::softOn : Vsc32PedalAction::softOff;
        break;
      case 65U:
        result.action = event.midi[2] >= 64U
            ? Vsc32PedalAction::portamentoOn
            : Vsc32PedalAction::portamentoOff;
        break;
      case 5U: result.action = Vsc32PedalAction::portamentoTime; break;
      case 84U: result.action = Vsc32PedalAction::portamentoControl; break;
      default: return result;
    }
    if (event.sourcePort >= midiPortCount) return {};
    result.sourcePort = event.sourcePort;
    result.sourceChannel = static_cast<std::uint8_t>(event.midi[0] & 0x0fU);
    result.value = event.midi[2];
    result.accepted = vsc32ProjectionAcceptsMidi1(event, projection);
    return result;
  }
};

// Event-boundary renderer join.  The reducer remains the authority for MIDI
// semantics; this value-only result gives a native renderer one validated,
// receive-mask-filtered frame for every channel-message family without
// carrying a reducer reference or owner handle across the ADEL boundary.
enum class Vsc32RendererEventKind : std::uint8_t {
  invalid,
  noteOn,
  noteOff,
  polyPressure,
  controlChange,
  programChange,
  channelPressure,
  pitchBend,
};

enum class Vsc32RendererEventStatus : std::uint8_t {
  invalid,
  ignored,
  accepted,
};

struct Vsc32RendererEventJoinContract {
  bool midi1ShapeValidated{true};
  bool sourcePortBound{true};
  bool receiveMaskApplied{true};
  bool noteLifecycleProjected{true};
  bool keyboardRangeApplied{true};
  bool controllerProjection{true};
  bool modulationProjection{true};
  bool channelPressureProjection{true};
  bool pitchProjection{true};
  bool programProjection{true};
  bool programRejectionApplied{true};
  bool effectRoutingProjection{true};
  bool allocationFree{true};
  bool sysexRemainsSeparate{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return midi1ShapeValidated && sourcePortBound && receiveMaskApplied &&
           noteLifecycleProjected && keyboardRangeApplied &&
           controllerProjection &&
           modulationProjection && channelPressureProjection &&
            pitchProjection && programProjection && programRejectionApplied &&
            effectRoutingProjection &&
           allocationFree && sysexRemainsSeparate;
  }
};

struct Vsc32RendererEventJoinResult {
  Vsc32RendererEventStatus status{Vsc32RendererEventStatus::invalid};
  Vsc32RendererEventKind kind{Vsc32RendererEventKind::invalid};
  std::uint8_t port{};
  std::uint8_t channel{};
  std::uint8_t note{};
  std::uint8_t velocity{};
  Vsc32RendererControlFrame controls{};
  Vsc32ModulationFrame modulation{};
  Vsc32EffectRoutingFrame effects{};

  [[nodiscard]] bool valid() const noexcept {
    if (status == Vsc32RendererEventStatus::invalid ||
        static_cast<std::uint8_t>(status) >
            static_cast<std::uint8_t>(Vsc32RendererEventStatus::accepted) ||
        kind == Vsc32RendererEventKind::invalid || port >= midiPortCount ||
        static_cast<std::uint8_t>(kind) >
            static_cast<std::uint8_t>(Vsc32RendererEventKind::pitchBend) ||
        channel >= midiChannelCount || !controls.valid() ||
        !modulation.valid() || !effects.valid())
      return false;
    if ((kind == Vsc32RendererEventKind::noteOn ||
         kind == Vsc32RendererEventKind::noteOff ||
         kind == Vsc32RendererEventKind::polyPressure) && note >= 128U)
      return false;
    return velocity < 128U;
  }
};

// Timed event frame retained by the fixed-storage consumer.  The control,
// modulation, and effect values are copied per boundary so a control change
// in the middle of a render block cannot retroactively alter an earlier event.
// The frame is still pointer-free and bounded by the 512-entry timeline.
struct Vsc32RendererEventDescriptor {
  std::uint32_t sampleOffset{};
  Vsc32RendererEventStatus status{Vsc32RendererEventStatus::invalid};
  Vsc32RendererEventKind kind{Vsc32RendererEventKind::invalid};
  std::uint8_t port{};
  std::uint8_t channel{};
  std::uint8_t note{};
  std::uint8_t velocity{};
  // Post-reducer receive fan-out for this source event.  Keeping the target
  // mask in the timed value frame lets a native renderer reproduce routing
  // without rediscovering it from raw MIDI or mutable reducer state.
  std::uint16_t targetRouteMask{};
  Vsc32RendererControlFrame controls{};
  Vsc32ModulationFrame modulation{};
  Vsc32EffectRoutingFrame effects{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return status != Vsc32RendererEventStatus::invalid &&
           static_cast<std::uint8_t>(status) <=
               static_cast<std::uint8_t>(Vsc32RendererEventStatus::accepted) &&
           kind != Vsc32RendererEventKind::invalid &&
           static_cast<std::uint8_t>(kind) <=
               static_cast<std::uint8_t>(Vsc32RendererEventKind::pitchBend) &&
           port < midiPortCount && channel < midiChannelCount && note < 128U &&
           velocity < 128U && targetRouteMask <= 0xffffU &&
           controls.valid() && modulation.valid() &&
           effects.valid() && controls.port == port && controls.channel == channel &&
           modulation.port == port && modulation.channel == channel;
  }

  [[nodiscard]] static constexpr bool routeMatches(
      const Vsc32RendererEventDescriptor& event,
      const Vsc32ReceiveChannelRouteFrame& route) noexcept {
    return event.valid() && route.valid() &&
           event.port == route.sourcePort &&
           event.channel == route.sourceChannel &&
           event.targetRouteMask == route.targetMask;
  }

  [[nodiscard]] static constexpr Vsc32RendererEventDescriptor from(
      const Vsc32RendererEventJoinResult& event,
      const std::uint32_t offset,
      const std::uint16_t targetRouteMask = 0U) noexcept {
    return {offset, event.status, event.kind, event.port, event.channel,
            event.note, event.velocity, targetRouteMask, event.controls,
            event.modulation, event.effects};
  }
};

// Standalone fixed-capacity event consumer for native renderers.  The
// projection timeline remains the producer; this boundary copies validated
// sample offsets and per-event snapshots without exposing reducer state.
struct Vsc32RendererEventConsumerContract {
  static constexpr std::size_t capacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  bool fixedCapacity{true};
  bool sampleOffsetsForwarded{true};
  bool eventOffsetOrderGuarded{true};
  bool controlSnapshotsForwarded{true};
  bool modulationSnapshotsForwarded{true};
  bool effectSnapshotsForwarded{true};
  bool targetRouteMaskForwarded{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool capacityBound{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return capacity == Vsc32EventSchedulerContract::shortQueueCapacity &&
           capacity != 0U && fixedCapacity && capacityBound &&
           sampleOffsetsForwarded &&
           eventOffsetOrderGuarded &&
           controlSnapshotsForwarded && modulationSnapshotsForwarded &&
           effectSnapshotsForwarded && targetRouteMaskForwarded &&
           transactionalSync &&
           allocationFree;
  }
};

class Vsc32RendererEventValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32RendererEventConsumerContract::capacity;
  static_assert(capacity == Vsc32EventSchedulerContract::shortQueueCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32RendererEventDescriptor> events) noexcept {
    if (events.size() > capacity) return false;
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < events.size(); ++index) {
      if (!events[index].valid()) return false;
      if (!first && events[index].sampleOffset < previousOffset) return false;
      previousOffset = events[index].sampleOffset;
      first = false;
    }
    events_.fill({});
    for (std::size_t index = 0U; index < events.size(); ++index) {
      events_[index] = events[index];
    }
    count_ = events.size();
    return true;
  }

  void reset() noexcept {
    events_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && events_[index].valid();
  }
  [[nodiscard]] const Vsc32RendererEventDescriptor& event(
      const std::size_t index) const noexcept {
    return events_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32RendererEventDescriptor, capacity> events_{};
  std::size_t count_{};
};

// Dispatch policy for the delegated MIDI-1 renderer.  The event join is the
// ADEL authority for receive-mask, keyboard-range, quiet-reset, and program
// rejection decisions; the adapter must not rediscover those decisions from
// raw bytes when materializing a delegate batch.
struct Vsc32RendererEventDispatchContract {
  bool acceptedStatusRequired{true};
  bool ignoredEventsSuppressed{true};
  bool invalidEventsSuppressed{true};
  bool targetRouteMaskRequired{true};
  bool descriptorRouteConsistencyGuarded{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return acceptedStatusRequired && ignoredEventsSuppressed &&
           invalidEventsSuppressed && targetRouteMaskRequired &&
           descriptorRouteConsistencyGuarded && allocationFree;
  }
};

class Vsc32RendererEventDispatchPolicy final {
 public:
  [[nodiscard]] static bool dispatchable(
      const Vsc32RendererEventJoinResult& event,
      const Vsc32ReceiveChannelRouteFrame& route) noexcept {
    return event.valid() && event.status == Vsc32RendererEventStatus::accepted &&
           route.valid() && !route.empty() &&
           route.sourcePort == event.port && route.sourceChannel == event.channel;
  }

  [[nodiscard]] static bool dispatchable(
      const Vsc32RendererEventJoinResult& event) noexcept {
    return event.valid() && event.status == Vsc32RendererEventStatus::accepted;
  }

  [[nodiscard]] static bool dispatchable(
      const Vsc32RendererEventDescriptor& event) noexcept {
    return event.valid() && event.status == Vsc32RendererEventStatus::accepted &&
           event.targetRouteMask != 0U;
  }

  [[nodiscard]] static bool dispatchable(
      const Vsc32RendererEventDescriptor& event,
      const Vsc32ReceiveChannelRouteFrame& route) noexcept {
    return dispatchable(event) && route.valid() &&
           Vsc32RendererEventDescriptor::routeMatches(event, route);
  }
};

class Vsc32RendererEventJoin final {
public:
  [[nodiscard]] static Vsc32RendererEventJoinResult resolve(
      const RenderEvent& event, const Vsc32PartRenderProjection& projection,
      const Vsc32GlobalControlFrame& global, const std::size_t port,
      const std::size_t channel) noexcept {
    Vsc32RendererEventJoinResult result;
    if (event.type != EventType::midi1 || port >= midiPortCount ||
        channel >= midiChannelCount || !projection.valid() ||
        event.sourcePort != port ||
        !global.valid() || event.midiSize > event.midi.size() ||
        !Vsc32Midi1MessageContract::valid(
            std::span<const std::uint8_t>{event.midi}.first(event.midiSize)))
      return result;
    result.port = static_cast<std::uint8_t>(port);
    result.channel = static_cast<std::uint8_t>(channel);
    result.controls = captureVsc32RendererControlFrame(
        projection, channel, port);
    result.modulation = captureVsc32ModulationFrame(result.controls);
    result.effects = captureVsc32EffectRoutingFrame(result.controls, global);
    if (!result.controls.valid() || !result.modulation.valid() ||
        !result.effects.valid())
      return {};
    const auto command = static_cast<std::uint8_t>(event.midi[0] & 0xf0U);
    switch (command) {
      case 0x80U: result.kind = Vsc32RendererEventKind::noteOff; break;
      case 0x90U:
        result.kind = event.midi[2] == 0U
            ? Vsc32RendererEventKind::noteOff
            : Vsc32RendererEventKind::noteOn;
        break;
      case 0xa0U: result.kind = Vsc32RendererEventKind::polyPressure; break;
      case 0xb0U: result.kind = Vsc32RendererEventKind::controlChange; break;
      case 0xc0U: result.kind = Vsc32RendererEventKind::programChange; break;
      case 0xd0U: result.kind = Vsc32RendererEventKind::channelPressure; break;
      case 0xe0U: result.kind = Vsc32RendererEventKind::pitchBend; break;
      default: return {};
    }
    result.note = event.midiSize > 1U ? event.midi[1] : 0U;
    result.velocity = event.midiSize > 2U ? event.midi[2] : 0U;
    const auto keyboardRangeAccepted =
        result.kind != Vsc32RendererEventKind::noteOn ||
        (result.note >= projection.keyboardRangeLow &&
         result.note <= projection.keyboardRangeHigh);
    const auto programAccepted =
        command != 0xc0U || Vsc32ProgramDelegationGuard::targetAccepted(
                                Vsc32ProgramDelegationContract{}, projection);
    result.status = vsc32ProjectionAcceptsMidi1(event, projection) &&
            keyboardRangeAccepted && programAccepted
        ? Vsc32RendererEventStatus::accepted
        : Vsc32RendererEventStatus::ignored;
    return result;
  }
};

// Per-voice renderer request assembled from the immutable voice record and
// its matching channel/global frames.  This is the direct ADEL join for
// lifecycle, velocity, envelope/cursor, pedals, modulation, receive gates,
// and effect routing; it contains no owner pointer and performs no DSP.
struct Vsc32VoiceRenderJoinContract {
  bool lifecycleBound{true};
  bool velocityNormalized{true};
  bool envelopeCursorBound{true};
  bool pedalsBound{true};
  bool modulationBound{true};
  bool modulationRenderBound{true};
  bool toneModifyRenderBound{true};
  bool receiveGateBound{true};
  bool effectRoutingBound{true};
  bool globalEffectParametersBound{true};
  bool zoneOrdinalBound{true};
  bool allocationFree{true};
  bool ownerDspExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return lifecycleBound && velocityNormalized && envelopeCursorBound &&
           pedalsBound && modulationBound && modulationRenderBound &&
           toneModifyRenderBound && receiveGateBound &&
           effectRoutingBound && globalEffectParametersBound &&
           zoneOrdinalBound && allocationFree && ownerDspExternal;
  }
};

struct Vsc32VoiceRenderRequest {
  Vsc32VoiceLifecycle lifecycle{Vsc32VoiceLifecycle::free};
  std::uint8_t port{};
  std::uint8_t channel{};
  std::uint8_t note{};
  std::uint16_t zoneIndex{};
  float velocityGain{};
  float envelopeLevel{};
  double samplePhase{};
  std::int8_t sampleDirection{1};
  bool sampleTraversedLoop{};
  Vsc32SampleCursorMode sampleCursorMode{Vsc32SampleCursorMode::forwardLoop};
  bool holdCaptured{};
  bool sostenutoCaptured{};
  bool noteEnabled{};
  Vsc32RendererControlFrame controls{};
  Vsc32ModulationFrame modulation{};
  Vsc32ModulationRenderFrame modulationRender{};
  Vsc32ToneModifyRenderFrame toneModifyRender{};
  Vsc32RpnTuningFrame tuning{};
  Vsc32ParameterSelectorFrame parameterSelector{};
  Vsc32EffectRoutingFrame effects{};
  Vsc32GlobalEffectParameterFrame globalEffects{};
  std::array<std::uint8_t, 2> universalReverbParameters{};
  std::array<std::uint8_t, 5> universalChorusParameters{};
  Vsc32GlobalTuningFrame globalTuning{};
  std::uint8_t globalKeyShift{64};
  std::uint8_t rawGlobalMasterVolume{127};
  std::uint8_t rawPerformanceVolumePercent{80};
  bool eqEnabled{true};
  std::uint16_t sampleIndex{};

  [[nodiscard]] bool valid() const noexcept {
    return port < midiPortCount && channel < midiChannelCount &&
           static_cast<std::uint8_t>(lifecycle) <=
               static_cast<std::uint8_t>(Vsc32VoiceLifecycle::release) &&
           note < 128U && std::isfinite(velocityGain) &&
           velocityGain >= 0.0F && velocityGain <= 1.0F &&
           std::isfinite(envelopeLevel) && envelopeLevel >= 0.0F &&
           envelopeLevel <= 1.0F && std::isfinite(samplePhase) &&
           samplePhase >= 0.0 && (sampleDirection == 1 || sampleDirection == -1) &&
           static_cast<std::uint8_t>(sampleCursorMode) <=
               static_cast<std::uint8_t>(Vsc32SampleCursorMode::pingPongLoop) &&
           controls.valid() && modulation.valid() && modulationRender.valid() &&
           toneModifyRender.valid() &&
           tuning.valid() &&
            parameterSelector.valid() &&
            effects.valid() && globalEffects.valid() && globalTuning.valid() &&
            std::all_of(universalReverbParameters.begin(),
                       universalReverbParameters.end(),
                       [](const std::uint8_t value) { return value < 128U; }) &&
            std::all_of(universalChorusParameters.begin(),
                       universalChorusParameters.end(),
                       [](const std::uint8_t value) { return value < 128U; }) &&
             globalKeyShift < 128U && rawGlobalMasterVolume < 128U &&
             rawPerformanceVolumePercent <= 100U &&
           controls.port == port && controls.channel == channel &&
           modulation.port == port && modulation.channel == channel &&
           modulationRender.values.port == port &&
           modulationRender.values.channel == channel &&
           toneModifyRender.values.port == port &&
           toneModifyRender.values.channel == channel &&
           tuning.port == port && tuning.channel == channel &&
           parameterSelector.port == port && parameterSelector.channel == channel;
  }
};

class Vsc32VoiceRenderJoin final {
public:
  [[nodiscard]] static Vsc32VoiceRenderRequest resolve(
      const Vsc32VoiceRenderFrame& frame,
      const Vsc32GlobalControlFrame& global = {}) noexcept {
    Vsc32VoiceRenderRequest result;
    if (!frame.valid()) return result;
    const auto& voice = frame.voice;
    const auto& controls = frame.controls;
    result.lifecycle = voice.lifecycle;
    result.port = voice.port;
    result.channel = voice.channel;
    result.note = voice.note;
    result.zoneIndex = voice.zoneIndex;
    result.sampleIndex = voice.sampleIndex;
    result.velocityGain = static_cast<float>(voice.velocity) / 127.0F;
    result.envelopeLevel = voice.envelopeLevel;
    result.samplePhase = voice.samplePhase;
    result.sampleDirection = voice.sampleDirection;
    result.sampleTraversedLoop = voice.sampleTraversedLoop;
    result.sampleCursorMode = voice.sampleCursorMode;
    result.holdCaptured = voice.holdCaptured;
    result.sostenutoCaptured = voice.sostenutoCaptured;
    result.noteEnabled = (controls.receiveMaskBits &
                          (std::uint32_t{1} << static_cast<std::uint8_t>(
                              MidiReceiveMask::notes))) != 0U &&
                         voice.lifecycle != Vsc32VoiceLifecycle::free;
    result.controls = controls;
    result.modulation = frame.modulation;
    result.modulationRender =
        Vsc32ModulationRenderJoin::resolve(controls);
    result.toneModifyRender =
        Vsc32ToneModifyRenderJoin::resolve(controls);
    result.tuning = frame.tuning;
    result.parameterSelector = frame.parameterSelector;
    result.globalEffects = global.effects;
    result.universalReverbParameters = global.universalReverbParameters;
    result.universalChorusParameters = global.universalChorusParameters;
    result.globalTuning = global.tuning;
    result.globalKeyShift = global.masterKeyShift;
    result.rawGlobalMasterVolume = global.rawMasterVolume;
    result.rawPerformanceVolumePercent = global.performanceVolumePercent;
    result.eqEnabled = controls.eqEnabled;
    // Global effect-enable switches have already been applied by the routing
    // frame producer; keeping this frame value-only avoids a second state read.
    result.effects = captureVsc32EffectRoutingFrame(controls, global);
    if (!result.effects.valid()) return {};
    return result;
  }
};

// Live pitch value handoff for one voice.  Pitch bend uses the recovered
// additive cents-domain law and is receive-mask gated before conversion.  RPN
// fine/coarse deltas stay in their documented protocol domains; the owner's
// cent/semitone conversion remains an explicit downstream input.
struct Vsc32VoicePitchValueContract {
  bool pitchBendRatioApplied{true};
  bool pitchBendReceiveGateApplied{true};
  bool rpnDeltasForwarded{true};
  bool globalTuningForwarded{true};
  bool partKeyShiftForwarded{true};
  bool partKeyShiftDeltaExposed{true};
  bool globalKeyShiftForwarded{true};
  bool globalKeyShiftDeltaExposed{true};
  bool rpnNullForwarded{true};
  bool ownerTableDecompositionForwarded{true};
  bool ownerTuningConversionExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return pitchBendRatioApplied && pitchBendReceiveGateApplied &&
           rpnDeltasForwarded && globalTuningForwarded &&
           partKeyShiftForwarded &&
           partKeyShiftDeltaExposed &&
           globalKeyShiftForwarded &&
           globalKeyShiftDeltaExposed &&
            rpnNullForwarded && ownerTableDecompositionForwarded &&
            ownerTuningConversionExternal &&
           allocationFree;
  }
};

struct Vsc32VoicePitchValueFrame {
  float pitchBendRatio{1.0F};
  double pitchBendCents{};
  std::int16_t fineTuneDelta{};
  std::int8_t coarseTuneDelta{};
  Vsc32GlobalTuningFrame globalTuning{};
  std::uint8_t partKeyShift{64};
  std::int8_t partKeyShiftDelta{};
  std::uint8_t globalKeyShift{64};
  std::int8_t globalKeyShiftDelta{};
  bool rpnNull{};
  bool pitchBendAccepted{};
  bool tuningAccepted{};
  bool ownerTuningConversionExternal{true};
  bool resolved{};
  // Append-only owner lookup coordinates from Vsc32PitchJoin. The native
  // boundary preserves the exact tenth-cent index, 12,000-unit fraction, and
  // signed octave for a later caller-owned table adapter.
  std::int32_t ownerTableIndex{};
  std::uint16_t ownerTableFraction{};
  std::int16_t ownerTableOctave{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && std::isfinite(pitchBendRatio) &&
           pitchBendRatio > 0.0F && pitchBendRatio <= 256.0F &&
           std::isfinite(pitchBendCents) && pitchBendCents >= -12700.0 &&
           pitchBendCents <= 12700.0 && fineTuneDelta >= -8192 &&
           fineTuneDelta <= 8191 && coarseTuneDelta >= -64 &&
           coarseTuneDelta <= 63 && globalTuning.valid() &&
           partKeyShift < 128U &&
           partKeyShiftDelta >= -64 && partKeyShiftDelta <= 63 &&
            partKeyShiftDelta == static_cast<std::int16_t>(partKeyShift) - 64 &&
            globalKeyShift < 128U &&
            globalKeyShiftDelta >= -64 && globalKeyShiftDelta <= 63 &&
            globalKeyShiftDelta ==
                static_cast<std::int16_t>(globalKeyShift) - 64 &&
             ownerTuningConversionExternal && ownerTableIndex >= -96000 &&
             ownerTableIndex <= 96000 && ownerTableFraction < 12000U &&
             ownerTableOctave >= -8 && ownerTableOctave <= 8;
  }
};

class Vsc32VoicePitchValueJoin final {
public:
  [[nodiscard]] static Vsc32VoicePitchValueFrame resolve(
      const Vsc32VoiceRenderRequest& request) noexcept {
    Vsc32VoicePitchValueFrame result;
    if (!request.valid()) return result;
    const auto pitchAccepted =
        (request.controls.receiveMaskBits &
         (std::uint32_t{1} << static_cast<std::uint8_t>(
             MidiReceiveMask::pitchBend))) != 0U;
    Vsc32PitchJoinInput input;
    input.pitchBend = pitchAccepted ? request.controls.pitchBend : 8192U;
    input.pitchBendSensitivity = request.controls.pitchBendSensitivity;
    const auto joined = Vsc32PitchJoin::resolve(input);
    if (!joined.valid()) return result;
    result.pitchBendRatio = static_cast<float>(joined.ratio);
    result.pitchBendCents = joined.pitchBendCents;
    result.fineTuneDelta = request.tuning.fineTuneDelta;
    result.coarseTuneDelta = request.tuning.coarseTuneDelta;
    result.globalTuning = request.globalTuning;
    result.partKeyShift = request.controls.keyShift;
    result.partKeyShiftDelta = static_cast<std::int8_t>(
        static_cast<std::int16_t>(request.controls.keyShift) - 64);
    result.globalKeyShift = request.globalKeyShift;
    result.globalKeyShiftDelta = static_cast<std::int8_t>(
        static_cast<std::int16_t>(request.globalKeyShift) - 64);
    result.rpnNull = request.parameterSelector.rpnNull();
    result.pitchBendAccepted = pitchAccepted;
    result.tuningAccepted = request.tuning.accepted;
    result.ownerTuningConversionExternal = true;
    result.ownerTableIndex = joined.ownerTableIndex;
    result.ownerTableFraction = joined.ownerTableFraction;
    result.ownerTableOctave = joined.ownerTableOctave;
    result.resolved = true;
    return result;
  }
};

// Fixed-capacity pitch-value consumer.  The receive-gated bend result, raw
// tuning/key-shift deltas, RPN-null state, and owner lookup coordinates are
// copied atomically for native renderers; cent/semitone conversion remains an
// owner-provided operation.
struct Vsc32VoicePitchValueConsumerContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool ownerTuningConversionExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && fixedCapacity &&
           capacityBound && transactionalSync && allocationFree &&
           ownerTuningConversionExternal;
  }
};

class Vsc32VoicePitchValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32VoicePitchValueConsumerContract::nativeCapacity;
  static_assert(capacity == Vsc32VoiceAllocator::capacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoicePitchValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    for (const auto& frame : frames)
      if (!frame.valid()) return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      candidateFrames_[index] = frames[index];
    frames_ = candidateFrames_;
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoicePitchValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoicePitchValueFrame, capacity> frames_{};
  std::array<Vsc32VoicePitchValueFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Receive-gated modulation values for one voice.  The normalized controls are
// consumed as value-only inputs; the owner's oscillator waveform, phase law,
// and pressure response remain downstream responsibilities.
struct Vsc32VoiceModulationValueContract {
  bool wheelGateApplied{true};
  bool channelPressureGateApplied{true};
  bool vibratoGateApplied{true};
  bool normalizedValuesForwarded{true};
  bool ownerEquationExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return wheelGateApplied && channelPressureGateApplied &&
           vibratoGateApplied && normalizedValuesForwarded &&
           ownerEquationExternal && allocationFree;
  }
};

struct Vsc32VoiceModulationValueFrame {
  Vsc32ModulationFrame values{};
  bool wheelAccepted{};
  bool channelPressureAccepted{};
  bool vibratoAccepted{};
  bool ownerEquationExternal{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && values.valid() && ownerEquationExternal;
  }
};

class Vsc32VoiceModulationValueJoin final {
public:
  [[nodiscard]] static Vsc32VoiceModulationValueFrame resolve(
      const Vsc32VoiceRenderRequest& request) noexcept {
    Vsc32VoiceModulationValueFrame result;
    if (!request.valid()) return result;
    const auto& source = request.modulationRender;
    result.values = source.values;
    result.wheelAccepted = source.wheelAccepted;
    result.channelPressureAccepted = source.channelPressureAccepted;
    result.vibratoAccepted = source.vibratoAccepted;
    if (!result.wheelAccepted) result.values.wheel = 0.0F;
    if (!result.channelPressureAccepted) result.values.channelPressure = 0.0F;
    if (!result.vibratoAccepted) {
      result.values.vibratoRate = 0.0F;
      result.values.vibratoDepth = 0.0F;
      result.values.vibratoDelay = 0.0F;
    }
    result.ownerEquationExternal = true;
    result.resolved = true;
    return result;
  }
};

// Fixed-capacity modulation consumer.  Keeping this narrow value handoff
// separate from the aggregate voice consumer lets a native renderer schedule
// controller/LFO inputs independently while retaining transactional semantics
// and the explicit owner-equation boundary.
struct Vsc32VoiceModulationValueConsumerContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool ownerEquationExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && fixedCapacity &&
           capacityBound && transactionalSync && allocationFree &&
           ownerEquationExternal;
  }
};

class Vsc32VoiceModulationValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32VoiceModulationValueConsumerContract::nativeCapacity;
  static_assert(capacity == Vsc32VoiceAllocator::capacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoiceModulationValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    for (const auto& frame : frames)
      if (!frame.valid()) return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      candidateFrames_[index] = frames[index];
    frames_ = candidateFrames_;
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoiceModulationValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoiceModulationValueFrame, capacity> frames_{};
  std::array<Vsc32VoiceModulationValueFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Receive-gated tone-modify values for one voice.  Relative deltas are kept
// in the documented centred byte domain; cutoff, envelope-time, and vibrato
// unit conversion remains owner data.
struct Vsc32VoiceToneModifyValueContract {
  bool relativeDeltasForwarded{true};
  bool receiveGateApplied{true};
  bool ownerUnitsExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return relativeDeltasForwarded && receiveGateApplied &&
           ownerUnitsExternal && allocationFree;
  }
};

struct Vsc32VoiceToneModifyValueFrame {
  std::array<std::int8_t, Vsc32ToneModifyJoinContract::fieldCount> relative{};
  bool accepted{};
  bool ownerUnitsExternal{true};
  bool resolved{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return resolved && ownerUnitsExternal &&
           std::all_of(relative.begin(), relative.end(),
                       [](const std::int8_t value) {
                         return value >= -64 && value <= 63;
                       });
  }
};

class Vsc32VoiceToneModifyValueJoin final {
public:
  [[nodiscard]] static Vsc32VoiceToneModifyValueFrame resolve(
      const Vsc32VoiceRenderRequest& request) noexcept {
    Vsc32VoiceToneModifyValueFrame result;
    if (!request.valid()) return result;
    result.accepted = request.toneModifyRender.accepted;
    if (result.accepted)
      result.relative = request.toneModifyRender.values.relative;
    result.ownerUnitsExternal = true;
    result.resolved = true;
    return result;
  }
};

// Fixed-capacity tone-modify consumer.  The relative NRPN deltas and receive
// gate are independently consumable by a native renderer; conversion into
// owner cutoff/envelope/vibrato units remains explicitly outside ADEL.
struct Vsc32VoiceToneModifyValueConsumerContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool ownerUnitsExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && fixedCapacity &&
           capacityBound && transactionalSync && allocationFree &&
           ownerUnitsExternal;
  }
};

class Vsc32VoiceToneModifyValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32VoiceToneModifyValueConsumerContract::nativeCapacity;
  static_assert(capacity == Vsc32VoiceAllocator::capacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoiceToneModifyValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    for (const auto& frame : frames)
      if (!frame.valid()) return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      candidateFrames_[index] = frames[index];
    frames_ = candidateFrames_;
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoiceToneModifyValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoiceToneModifyValueFrame, capacity> frames_{};
  std::array<Vsc32VoiceToneModifyValueFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Effective pedal state for one voice.  Capture flags come from the allocator;
// receive gates are evaluated against the matching channel frame.  This keeps
// source-port/channel identity explicit without claiming the owner's release
// ordering or pedal DSP law.
struct Vsc32VoicePedalValueContract {
  bool holdCaptureForwarded{true};
  bool sostenutoCaptureForwarded{true};
  bool holdReceiveGateApplied{true};
  bool sostenutoReceiveGateApplied{true};
  bool softReceiveGateApplied{true};
  bool portamentoReceiveGateApplied{true};
  bool ownerReleaseExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return holdCaptureForwarded && sostenutoCaptureForwarded &&
           holdReceiveGateApplied && sostenutoReceiveGateApplied &&
           softReceiveGateApplied && portamentoReceiveGateApplied &&
           ownerReleaseExternal && allocationFree;
  }
};

struct Vsc32VoicePedalValueFrame {
  bool holdActive{};
  bool sostenutoActive{};
  bool holdAccepted{};
  bool sostenutoAccepted{};
  bool softActive{};
  bool portamentoActive{};
  bool softAccepted{};
  bool portamentoAccepted{};
  bool ownerReleaseExternal{true};
  bool resolved{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return resolved && ownerReleaseExternal;
  }
};

class Vsc32VoicePedalValueJoin final {
public:
  [[nodiscard]] static Vsc32VoicePedalValueFrame resolve(
      const Vsc32VoiceRenderRequest& request) noexcept {
    Vsc32VoicePedalValueFrame result;
    if (!request.valid()) return result;
    result.holdAccepted =
        (request.controls.receiveMaskBits &
         (std::uint32_t{1} << static_cast<std::uint8_t>(
             MidiReceiveMask::holdPedal))) != 0U;
    result.sostenutoAccepted =
        (request.controls.receiveMaskBits &
         (std::uint32_t{1} << static_cast<std::uint8_t>(
             MidiReceiveMask::sostenuto))) != 0U;
    result.softAccepted =
        (request.controls.receiveMaskBits &
         (std::uint32_t{1} << static_cast<std::uint8_t>(
             MidiReceiveMask::controlChange))) != 0U;
    result.portamentoAccepted =
        (request.controls.receiveMaskBits &
         (std::uint32_t{1} << static_cast<std::uint8_t>(
             MidiReceiveMask::portamento))) != 0U;
    result.holdActive = result.holdAccepted && request.holdCaptured;
    result.sostenutoActive = result.sostenutoAccepted && request.sostenutoCaptured;
    result.softActive = result.softAccepted && request.controls.softPedal;
    result.portamentoActive = result.portamentoAccepted &&
        request.controls.portamento;
    result.ownerReleaseExternal = true;
    result.resolved = true;
    return result;
  }
};

// Fixed-capacity pedal consumer.  The effective Hold/Sostenuto capture,
// switch states, and receive-gate decisions are copied as one validated batch
// so a native renderer can consume them without reaching back into mutable
// allocator or reducer state.  Release ordering and pedal DSP remain owner
// responsibilities.
struct Vsc32VoicePedalValueConsumerContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool ownerReleaseExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && fixedCapacity &&
           capacityBound && transactionalSync && allocationFree &&
           ownerReleaseExternal;
  }
};

class Vsc32VoicePedalValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32VoicePedalValueConsumerContract::nativeCapacity;
  static_assert(capacity == Vsc32VoiceAllocator::capacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoicePedalValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    for (const auto& frame : frames)
      if (!frame.valid()) return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      candidateFrames_[index] = frames[index];
    frames_ = candidateFrames_;
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoicePedalValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoicePedalValueFrame, capacity> frames_{};
  std::array<Vsc32VoicePedalValueFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Effect-routing value handoff for one voice.  The routing frame already
// contains receive-mask/global-switch gating; this consumer makes those
// normalized sends and the EQ switch explicit without entering private effect
// recurrences or allocating effect storage.
struct Vsc32VoiceEffectValueContract {
  bool sendMaskForwarded{true};
  bool globalSwitchGatesPreserved{true};
  bool tvfGateForwarded{true};
  bool eqSwitchForwarded{true};
  bool globalParametersForwarded{true};
  bool ownerRecurrenceExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return sendMaskForwarded && globalSwitchGatesPreserved &&
           tvfGateForwarded && eqSwitchForwarded &&
           globalParametersForwarded &&
           ownerRecurrenceExternal && allocationFree;
  }
};

struct Vsc32VoiceEffectValueFrame {
  Vsc32EffectRoutingFrame routing{};
  Vsc32GlobalEffectParameterFrame globalParameters{};
  bool eqEnabled{};
  bool ownerRecurrenceExternal{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && routing.valid() && globalParameters.valid() &&
           ownerRecurrenceExternal;
  }
};

class Vsc32VoiceEffectValueJoin final {
public:
  [[nodiscard]] static Vsc32VoiceEffectValueFrame resolve(
      const Vsc32VoiceRenderRequest& request) noexcept {
    Vsc32VoiceEffectValueFrame result;
    if (!request.valid()) return result;
    result.routing = request.effects;
    result.globalParameters = request.globalEffects;
    result.eqEnabled = request.eqEnabled;
    result.ownerRecurrenceExternal = true;
    result.resolved = true;
    return result;
  }
};

// Fixed-capacity effect-value consumer.  Normalized sends, TVF/EQ switches,
// and global parameter bytes are copied as an atomic batch; private effect
// recurrences and filter ownership remain outside this value handoff.
struct Vsc32VoiceEffectValueConsumerContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool ownerRecurrenceExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && fixedCapacity &&
           capacityBound && transactionalSync && allocationFree &&
           ownerRecurrenceExternal;
  }
};

class Vsc32VoiceEffectValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32VoiceEffectValueConsumerContract::nativeCapacity;
  static_assert(capacity == Vsc32VoiceAllocator::capacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoiceEffectValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    for (const auto& frame : frames)
      if (!frame.valid()) return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      candidateFrames_[index] = frames[index];
    frames_ = candidateFrames_;
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoiceEffectValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoiceEffectValueFrame, capacity> frames_{};
  std::array<Vsc32VoiceEffectValueFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Selector values are the last part of the voice request that was previously
// only marked as consumed by the aggregate bitmask.  Keep the parameter
// latches, pending bank bytes, resolved tone identity, channel mode, and
// receive gates explicit at the native boundary; catalog lookup and owner
// dispatch remain external.
struct Vsc32VoiceSelectorValueContract {
  bool parameterSelectorForwarded{true};
  bool toneSelectionForwarded{true};
  bool pendingBankSelectionForwarded{true};
  bool channelModeForwarded{true};
  bool channelModeValueForwarded{true};
  bool receiveGatesPreserved{true};
  bool ownerDispatchExternal{true};
  bool allocationFree{true};
  bool localControlForwarded{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return parameterSelectorForwarded && toneSelectionForwarded &&
           pendingBankSelectionForwarded &&
           channelModeForwarded && channelModeValueForwarded &&
           receiveGatesPreserved &&
           ownerDispatchExternal && allocationFree && localControlForwarded;
  }
};

struct Vsc32VoiceSelectorValueFrame {
  Vsc32ParameterSelectorFrame parameterSelector{};
  GsToneSelection tone{};
  std::uint8_t pendingBankMsb{};
  std::uint8_t pendingBankLsb{};
  GsToneMap toneMapNumber{GsToneMap::selected};
  GsToneMap selectedToneMap{GsToneMap::sc88};
  MidiChannelMode channelMode{MidiChannelMode::poly};
  std::uint8_t channelModeValue{};
  bool localControl{true};
  bool notesAccepted{};
  bool programAccepted{};
  bool bankSelectAccepted{};
  bool bankSelectLsbAccepted{};
  bool channelModeAccepted{};
  bool ownerDispatchExternal{true};
  bool resolved{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto toneMapValid = [](const GsToneMap map) constexpr noexcept {
      return static_cast<std::uint8_t>(map) <=
          static_cast<std::uint8_t>(GsToneMap::sc8820);
    };
    return resolved && parameterSelector.valid() &&
           pendingBankMsb < 128U && pendingBankLsb < 128U &&
           tone.bankMsb < 128U &&
           tone.bankLsb < 128U && tone.program < 128U &&
           toneMapValid(tone.resolvedMap) && toneMapValid(toneMapNumber) &&
           toneMapValid(selectedToneMap) &&
           static_cast<std::uint8_t>(channelMode) >=
               static_cast<std::uint8_t>(MidiChannelMode::omniOff) &&
           static_cast<std::uint8_t>(channelMode) <=
               static_cast<std::uint8_t>(MidiChannelMode::poly) &&
           midiChannelModeValueValid(channelMode, channelModeValue) &&
           ownerDispatchExternal;
  }
};

class Vsc32VoiceSelectorValueJoin final {
public:
  [[nodiscard]] static Vsc32VoiceSelectorValueFrame resolve(
      const Vsc32VoiceRenderRequest& request) noexcept {
    Vsc32VoiceSelectorValueFrame result;
    if (!request.valid()) return result;
    result.parameterSelector = request.parameterSelector;
    result.tone = request.controls.tone;
    result.pendingBankMsb = request.controls.pendingBankMsb;
    result.pendingBankLsb = request.controls.pendingBankLsb;
    result.toneMapNumber = request.controls.toneMapNumber;
    result.selectedToneMap = request.controls.selectedToneMap;
    result.channelMode = request.controls.channelMode;
    result.channelModeValue = request.controls.channelModeValue;
    result.localControl = request.controls.localControl;
    const auto enabled = [&request](const MidiReceiveMask mask) noexcept {
      return (request.controls.receiveMaskBits &
              (std::uint32_t{1} << static_cast<std::uint8_t>(mask))) != 0U;
    };
    result.notesAccepted = enabled(MidiReceiveMask::notes);
    result.programAccepted = enabled(MidiReceiveMask::programChange);
    result.bankSelectAccepted = enabled(MidiReceiveMask::bankSelect);
    result.bankSelectLsbAccepted = enabled(MidiReceiveMask::bankSelectLsb);
    result.channelModeAccepted = enabled(MidiReceiveMask::channelMode);
    result.ownerDispatchExternal = true;
    result.resolved = true;
    return result;
  }
};

// Fixed-capacity selector consumer.  Parameter latches, tone/map selection,
// pending bank bytes, channel mode, Local Control, and receive gates are
// copied together after validation; catalog lookup and owner dispatch remain
// external to ADEL.
struct Vsc32VoiceSelectorValueConsumerContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool ownerDispatchExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && fixedCapacity &&
           capacityBound && transactionalSync && allocationFree &&
           ownerDispatchExternal;
  }
};

class Vsc32VoiceSelectorValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32VoiceSelectorValueConsumerContract::nativeCapacity;
  static_assert(capacity == Vsc32VoiceAllocator::capacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoiceSelectorValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    for (const auto& frame : frames)
      if (!frame.valid()) return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      candidateFrames_[index] = frames[index];
    frames_ = candidateFrames_;
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoiceSelectorValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoiceSelectorValueFrame, capacity> frames_{};
  std::array<Vsc32VoiceSelectorValueFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Cursor/lifecycle values are made explicit alongside the selector handoff so
// native code need not unpack them from the aggregate request.  The prepared
// sample kernel remains an owner responsibility; this frame only carries the
// validated phase, direction, loop traversal, zone ordinal, and note gate.
struct Vsc32VoiceCursorValueContract {
  bool cursorStateForwarded{true};
  bool lifecycleForwarded{true};
  bool panicGenerationsForwarded{true};
  bool zoneOrdinalForwarded{true};
  bool sampleIndexForwarded{true};
  bool noteEnableGateForwarded{true};
  bool ownerKernelExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return cursorStateForwarded && lifecycleForwarded &&
           panicGenerationsForwarded &&
           zoneOrdinalForwarded && sampleIndexForwarded &&
           noteEnableGateForwarded &&
           ownerKernelExternal && allocationFree;
  }
};

struct Vsc32VoiceCursorValueFrame {
  Vsc32VoiceLifecycle lifecycle{Vsc32VoiceLifecycle::free};
  std::uint64_t allSoundOffGeneration{};
  std::uint64_t allNotesOffGeneration{};
  std::uint16_t zoneIndex{};
  std::uint16_t sampleIndex{};
  double samplePhase{};
  std::int8_t sampleDirection{1};
  bool sampleTraversedLoop{};
  Vsc32SampleCursorMode sampleCursorMode{Vsc32SampleCursorMode::forwardLoop};
  bool noteEnabled{};
  bool active{};
  bool ownerKernelExternal{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved &&
           static_cast<std::uint8_t>(lifecycle) <=
               static_cast<std::uint8_t>(Vsc32VoiceLifecycle::release) &&
           std::isfinite(samplePhase) && samplePhase >= 0.0 &&
           (sampleDirection == 1 || sampleDirection == -1) &&
           static_cast<std::uint8_t>(sampleCursorMode) <=
               static_cast<std::uint8_t>(Vsc32SampleCursorMode::pingPongLoop) &&
           active == (lifecycle != Vsc32VoiceLifecycle::free) &&
           ownerKernelExternal;
  }
};

class Vsc32VoiceCursorValueJoin final {
public:
  [[nodiscard]] static Vsc32VoiceCursorValueFrame resolve(
      const Vsc32VoiceRenderRequest& request) noexcept {
    Vsc32VoiceCursorValueFrame result;
    if (!request.valid()) return result;
    result.lifecycle = request.lifecycle;
    result.allSoundOffGeneration = request.controls.allSoundOffGeneration;
    result.allNotesOffGeneration = request.controls.allNotesOffGeneration;
    result.zoneIndex = request.zoneIndex;
    result.sampleIndex = request.sampleIndex;
    result.samplePhase = request.samplePhase;
    result.sampleDirection = request.sampleDirection;
    result.sampleTraversedLoop = request.sampleTraversedLoop;
    result.sampleCursorMode = request.sampleCursorMode;
    result.noteEnabled = request.noteEnabled;
    result.active = request.lifecycle != Vsc32VoiceLifecycle::free;
    result.ownerKernelExternal = true;
    result.resolved = true;
    return result;
  }
};

// Fixed-capacity cursor/lifecycle consumer.  The phase, traversal direction,
// loop mode, panic generations, zone/sample ordinals, and note gate are copied
// atomically so a prepared-sample kernel can consume a stable frame without
// reading mutable allocator state.
struct Vsc32VoiceCursorValueConsumerContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool ownerKernelExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && fixedCapacity &&
           capacityBound && transactionalSync && allocationFree &&
           ownerKernelExternal;
  }
};

class Vsc32VoiceCursorValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32VoiceCursorValueConsumerContract::nativeCapacity;
  static_assert(capacity == Vsc32VoiceAllocator::capacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoiceCursorValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    for (const auto& frame : frames)
      if (!frame.valid()) return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      candidateFrames_[index] = frames[index];
    frames_ = candidateFrames_;
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoiceCursorValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoiceCursorValueFrame, capacity> frames_{};
  std::array<Vsc32VoiceCursorValueFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Portamento controls are value-level inputs even when the previous-note
// trajectory is owned by the renderer.  Preserve the time/control bytes and
// receive-gated enable state without inventing a start/target history.
struct Vsc32VoicePortamentoValueContract {
  bool controlsForwarded{true};
  bool enabledForwarded{true};
  bool receiveGateApplied{true};
  bool ownerTrajectoryExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return controlsForwarded && enabledForwarded && receiveGateApplied &&
           ownerTrajectoryExternal && allocationFree;
  }
};

struct Vsc32VoicePortamentoValueFrame {
  std::uint8_t timeControl{};
  std::uint8_t portamentoControl{};
  bool enabled{};
  bool accepted{};
  bool ownerTrajectoryExternal{true};
  bool resolved{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return resolved && timeControl < 128U && portamentoControl < 128U &&
           ownerTrajectoryExternal;
  }
};

class Vsc32VoicePortamentoValueJoin final {
public:
  [[nodiscard]] static Vsc32VoicePortamentoValueFrame resolve(
      const Vsc32VoiceRenderRequest& request) noexcept {
    Vsc32VoicePortamentoValueFrame result;
    if (!request.valid()) return result;
    result.timeControl = request.controls.portamentoTime;
    result.portamentoControl = request.controls.portamentoControl;
    result.enabled = request.controls.portamento;
    result.accepted = result.enabled &&
        (request.controls.receiveMaskBits &
         (std::uint32_t{1} << static_cast<std::uint8_t>(
             MidiReceiveMask::portamento))) != 0U;
    result.ownerTrajectoryExternal = true;
    result.resolved = true;
    return result;
  }
};

// Fixed-capacity portamento consumer.  The documented time/control bytes and
// receive-gated enable decision are copied transactionally; previous-note
// trajectory, duration tables, and interpolation remain owner responsibilities.
struct Vsc32VoicePortamentoValueConsumerContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool ownerTrajectoryExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && fixedCapacity &&
           capacityBound && transactionalSync && allocationFree &&
           ownerTrajectoryExternal;
  }
};

class Vsc32VoicePortamentoValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32VoicePortamentoValueConsumerContract::nativeCapacity;
  static_assert(capacity == Vsc32VoiceAllocator::capacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoicePortamentoValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    for (const auto& frame : frames)
      if (!frame.valid()) return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      candidateFrames_[index] = frames[index];
    frames_ = candidateFrames_;
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoicePortamentoValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoicePortamentoValueFrame, capacity> frames_{};
  std::array<Vsc32VoicePortamentoValueFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Remaining per-part configuration values are kept explicit for the native
// consumer: transposition, velocity shaping, key range, controller routing,
// and scale-tuning bytes.  Their owner mapping and response curves remain
// outside this value-only boundary.
struct Vsc32VoicePartValueContract {
  static constexpr std::uint8_t minimumKeyShift = 0x28U;
  static constexpr std::uint8_t maximumKeyShift = 0x58U;
  bool assignModeForwarded{true};
  bool keyShiftForwarded{true};
  bool keyShiftRangeClamped{true};
  bool zeroPanNormalized{true};
  bool controllerSlotThresholdEnforced{true};
  bool fineTune14BitForwarded{true};
  bool receiveGatesApplied{true};
  bool toneModifyNoOpOffsetPreserved{true};
  bool velocitySenseDeltasExposed{true};
  bool velocitySenseForwarded{true};
  bool keyboardRangeForwarded{true};
  bool controllerAssignmentsForwarded{true};
  bool scaleTuningForwarded{true};
  bool scaleTuningDeltasExposed{true};
  bool receiveMaskForwarded{true};
  bool ownerMappingExternal{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return assignModeForwarded && keyShiftForwarded && keyShiftRangeClamped &&
           zeroPanNormalized && controllerSlotThresholdEnforced &&
           fineTune14BitForwarded && receiveGatesApplied &&
           toneModifyNoOpOffsetPreserved &&
           velocitySenseDeltasExposed && velocitySenseForwarded &&
           keyboardRangeForwarded && controllerAssignmentsForwarded &&
           scaleTuningForwarded && scaleTuningDeltasExposed &&
           receiveMaskForwarded &&
           ownerMappingExternal && allocationFree;
  }
};

// Explicit negative-map spans from the recovered 40 1p table. The adjacent
// 24..29 region is intentionally excluded here because the public VSC manual
// maps 23/24 to receive-bank controls; that evidence conflict stays visible
// rather than being silently resolved in favor of the owner table.
struct Vsc32PartNoOpBoundaryContract {
  bool offsets17To18Consumed{true};
  bool offsets2dTo2fConsumed{true};
  bool offset33Consumed{true};
  bool offsets38To3fConsumed{true};
  bool offsets4cTo58Consumed{true};
  bool conflicting24To29NotPromoted{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return offsets17To18Consumed && offsets2dTo2fConsumed &&
           offset33Consumed && offsets38To3fConsumed &&
           offsets4cTo58Consumed && conflicting24To29NotPromoted &&
           allocationFree;
  }
};

struct Vsc32VoicePartValueFrame {
  GsAssignMode assignMode{GsAssignMode::limitedMulti};
  std::uint8_t keyShift{64};
  std::uint8_t velocitySenseDepth{64};
  std::uint8_t velocitySenseOffset{64};
  std::int8_t velocitySenseDepthDelta{};
  std::int8_t velocitySenseOffsetDelta{};
  std::uint8_t keyboardRangeLow{};
  std::uint8_t keyboardRangeHigh{127};
  std::uint8_t cc1Controller{16};
  std::uint8_t cc2Controller{17};
  std::uint32_t receiveMaskBits{
      Vsc32PartRenderProjection::receiveMaskValidBits};
  std::array<std::uint8_t, 12> scaleTuning{64, 64, 64, 64, 64, 64,
                                            64, 64, 64, 64, 64, 64};
  std::array<std::int8_t, 12> scaleTuningDeltas{};
  bool ownerMappingExternal{true};
  bool resolved{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (!resolved || static_cast<std::uint8_t>(assignMode) >
            static_cast<std::uint8_t>(GsAssignMode::fullMulti) ||
        keyShift < Vsc32VoicePartValueContract::minimumKeyShift ||
        keyShift > Vsc32VoicePartValueContract::maximumKeyShift ||
        velocitySenseDepth >= 128U ||
        velocitySenseOffset >= 128U || keyboardRangeLow > keyboardRangeHigh ||
        keyboardRangeHigh >= 128U || cc1Controller >= 128U ||
        cc2Controller >= 128U ||
        (receiveMaskBits & ~Vsc32PartRenderProjection::receiveMaskValidBits) !=
            0U || !ownerMappingExternal)
      return false;
    if (velocitySenseDepthDelta < -64 || velocitySenseDepthDelta > 63 ||
        velocitySenseOffsetDelta < -64 || velocitySenseOffsetDelta > 63 ||
        velocitySenseDepthDelta !=
            static_cast<std::int16_t>(velocitySenseDepth) - 64 ||
        velocitySenseOffsetDelta !=
            static_cast<std::int16_t>(velocitySenseOffset) - 64)
      return false;
    for (std::size_t index = 0U; index < scaleTuning.size(); ++index) {
      if (scaleTuning[index] >= 128U || scaleTuningDeltas[index] < -64 ||
          scaleTuningDeltas[index] > 63 ||
          scaleTuningDeltas[index] !=
              static_cast<std::int16_t>(scaleTuning[index]) - 64)
        return false;
    }
    return true;
  }
};

class Vsc32VoicePartValueJoin final {
public:
  [[nodiscard]] static Vsc32VoicePartValueFrame resolve(
      const Vsc32VoiceRenderRequest& request) noexcept {
    Vsc32VoicePartValueFrame result;
    if (!request.valid()) return result;
    const auto& controls = request.controls;
    result.assignMode = controls.assignMode;
    result.keyShift = controls.keyShift;
    result.velocitySenseDepth = controls.velocitySenseDepth;
    result.velocitySenseOffset = controls.velocitySenseOffset;
    result.velocitySenseDepthDelta = static_cast<std::int8_t>(
        static_cast<std::int16_t>(controls.velocitySenseDepth) - 64);
    result.velocitySenseOffsetDelta = static_cast<std::int8_t>(
        static_cast<std::int16_t>(controls.velocitySenseOffset) - 64);
    result.keyboardRangeLow = controls.keyboardRangeLow;
    result.keyboardRangeHigh = controls.keyboardRangeHigh;
    result.cc1Controller = controls.cc1Controller;
    result.cc2Controller = controls.cc2Controller;
    result.receiveMaskBits = controls.receiveMaskBits;
    result.scaleTuning = controls.scaleTuning;
    for (std::size_t index = 0U; index < result.scaleTuning.size(); ++index)
      result.scaleTuningDeltas[index] = static_cast<std::int8_t>(
          static_cast<std::int16_t>(result.scaleTuning[index]) - 64);
    result.ownerMappingExternal = true;
    result.resolved = true;
    return result;
  }
};

// Fixed-capacity per-part value consumer.  Assignment mode, bounded
// transposition, velocity/key shaping, controller routing, scale tuning, and
// receive-mask state are copied as a validated batch; owner mapping curves and
// catalog semantics remain external.
struct Vsc32VoicePartValueConsumerContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool fixedCapacity{true};
  bool capacityBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool ownerMappingExternal{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && fixedCapacity &&
           capacityBound && transactionalSync && allocationFree &&
           ownerMappingExternal;
  }
};

class Vsc32VoicePartValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32VoicePartValueConsumerContract::nativeCapacity;
  static_assert(capacity == Vsc32VoiceAllocator::capacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoicePartValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    for (const auto& frame : frames)
      if (!frame.valid()) return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      candidateFrames_[index] = frames[index];
    frames_ = candidateFrames_;
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoicePartValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoicePartValueFrame, capacity> frames_{};
  std::array<Vsc32VoicePartValueFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Native value-only voice consumer.  The state-to-voice join above already
// assembles the complete request; this second boundary makes the consumer
// contract executable without reaching back into the reducer or delegated
// renderer.  The bounded gain product and receive-gated live pitch-bend ratio
// are the deliberately applied scalar laws at this layer. Owner envelope
// curves, tuning conversion, modulation equations, pitch tables, and effect
// recurrences remain copied values with an explicit defer flag.
struct Vsc32VoiceRenderValueContract {
  static constexpr std::size_t nativeCapacity = 64U;
  static constexpr std::uint32_t lifecycle = 1U << 0U;
  static constexpr std::uint32_t amplitude = 1U << 1U;
  static constexpr std::uint32_t sampleCursor = 1U << 2U;
  static constexpr std::uint32_t pedals = 1U << 3U;
  static constexpr std::uint32_t modulation = 1U << 4U;
  static constexpr std::uint32_t toneModify = 1U << 5U;
  static constexpr std::uint32_t tuning = 1U << 6U;
  static constexpr std::uint32_t selectors = 1U << 7U;
  static constexpr std::uint32_t effects = 1U << 8U;
  static constexpr std::uint32_t globalEffects = 1U << 9U;
  static constexpr std::uint32_t eq = 1U << 10U;
  static constexpr std::uint32_t pitch = 1U << 11U;
  static constexpr std::uint32_t modulationValues = 1U << 12U;
  static constexpr std::uint32_t toneModifyValues = 1U << 13U;
  static constexpr std::uint32_t pedalValues = 1U << 14U;
  static constexpr std::uint32_t effectValues = 1U << 15U;
  static constexpr std::uint32_t cursorValues = 1U << 16U;
  static constexpr std::uint32_t portamentoValues = 1U << 17U;
  static constexpr std::uint32_t partValues = 1U << 18U;
  static constexpr std::uint32_t globalSourceValues = 1U << 19U;
  static constexpr std::uint32_t allFields =
      lifecycle | amplitude | sampleCursor | pedals | modulation |
      toneModify | tuning | selectors | effects | globalEffects | eq | pitch |
      modulationValues | toneModifyValues | pedalValues | effectValues |
      cursorValues | portamentoValues | partValues | globalSourceValues;

  bool requestCopied{true};
  bool amplitudeProductApplied{true};
  bool ownerDspDeferred{true};
  bool transactionalSync{true};
  bool capacityBound{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity && requestCopied &&
           amplitudeProductApplied && ownerDspDeferred && transactionalSync &&
           capacityBound && allocationFree && allFields ==
               (cursorValues | portamentoValues | partValues | effectValues |
                pedalValues | toneModifyValues | modulationValues | pitch |
                eq | globalEffects | effects | selectors | tuning |
                toneModify | modulation | pedals | sampleCursor | amplitude |
                lifecycle | globalSourceValues);
  }
};

struct Vsc32VoiceRenderValueFrame {
  Vsc32VoiceRenderRequest request{};
  float amplitudeGain{};
  Vsc32VoicePitchValueFrame pitch{};
  Vsc32VoiceSelectorValueFrame selectorValues{};
  Vsc32VoiceCursorValueFrame cursorValues{};
  Vsc32VoicePortamentoValueFrame portamentoValues{};
  Vsc32VoicePartValueFrame partValues{};
  Vsc32VoiceModulationValueFrame modulationValues{};
  Vsc32VoiceToneModifyValueFrame toneModifyValues{};
  Vsc32VoicePedalValueFrame pedalValues{};
  Vsc32VoiceEffectValueFrame effectValues{};
  std::uint32_t consumedFields{};
  bool ownerDspDeferred{true};

  [[nodiscard]] bool valid() const noexcept {
    return request.valid() && std::isfinite(amplitudeGain) &&
           amplitudeGain >= 0.0F && amplitudeGain <= 1.0F &&
           pitch.valid() &&
           selectorValues.valid() &&
           cursorValues.valid() &&
           portamentoValues.valid() &&
           partValues.valid() &&
           modulationValues.valid() &&
           toneModifyValues.valid() &&
           pedalValues.valid() &&
           effectValues.valid() &&
           consumedFields == Vsc32VoiceRenderValueContract::allFields &&
           ownerDspDeferred;
  }
};

class Vsc32VoiceRenderValueJoin final {
public:
  [[nodiscard]] static Vsc32VoiceRenderValueFrame resolve(
      const Vsc32VoiceRenderRequest& request) noexcept {
    Vsc32VoiceRenderValueFrame result;
    if (!request.valid()) return result;
    result.request = request;
    result.pitch = Vsc32VoicePitchValueJoin::resolve(request);
    if (!result.pitch.valid()) return {};
    result.selectorValues = Vsc32VoiceSelectorValueJoin::resolve(request);
    if (!result.selectorValues.valid()) return {};
    result.cursorValues = Vsc32VoiceCursorValueJoin::resolve(request);
    if (!result.cursorValues.valid()) return {};
    result.portamentoValues = Vsc32VoicePortamentoValueJoin::resolve(request);
    if (!result.portamentoValues.valid()) return {};
    result.partValues = Vsc32VoicePartValueJoin::resolve(request);
    if (!result.partValues.valid()) return {};
    result.modulationValues = Vsc32VoiceModulationValueJoin::resolve(request);
    if (!result.modulationValues.valid()) return {};
    result.toneModifyValues = Vsc32VoiceToneModifyValueJoin::resolve(request);
    if (!result.toneModifyValues.valid()) return {};
    result.pedalValues = Vsc32VoicePedalValueJoin::resolve(request);
    if (!result.pedalValues.valid()) return {};
    result.effectValues = Vsc32VoiceEffectValueJoin::resolve(request);
    if (!result.effectValues.valid()) return {};
    const auto active = request.lifecycle != Vsc32VoiceLifecycle::free;
    result.amplitudeGain = active
        ? request.velocityGain * request.envelopeLevel *
              request.controls.volumeGain * request.controls.expressionGain
        : 0.0F;
    result.consumedFields = Vsc32VoiceRenderValueContract::allFields;
    result.ownerDspDeferred = true;
    return result;
  }
};

// Fixed-capacity consumer storage for native voice inputs.  This is suitable
// for an audio-thread handoff: callers prepare the requests beforehand and
// sync() performs only bounded validation and trivially-copyable assignment.
class Vsc32VoiceRenderValueConsumer final {
public:
  static constexpr std::size_t capacity = Vsc32VoiceAllocator::capacity;
  static_assert(capacity == Vsc32VoiceRenderValueContract::nativeCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoiceRenderRequest> requests) noexcept {
    if (requests.size() > capacity) return false;
    for (const auto& request : requests)
      if (!Vsc32VoiceRenderValueJoin::resolve(request).valid()) return false;
    frames_.fill({});
    for (std::size_t index = 0U; index < requests.size(); ++index) {
      const auto frame = Vsc32VoiceRenderValueJoin::resolve(requests[index]);
      frames_[index] = frame;
    }
    count_ = requests.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoiceRenderValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoiceRenderValueFrame, capacity> frames_{};
  std::size_t count_{};
};

// Native value-to-audio boundary for one voice sample.  This deliberately
// consumes a finite mono sample supplied by the prepared-model renderer,
// applies the already-proven amplitude and centre-unity pan laws, and routes
// the resulting stereo contribution through the fixed effect buses.  Sample
// lookup, interpolation, envelope/tuning curves, and effect recurrences stay
// owner/native-DSP responsibilities and are represented by the defer flag.
struct Vsc32VoiceAudioJoinContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool amplitudeGainApplied{true};
  bool panBalanceApplied{true};
  bool effectRoutingApplied{true};
  bool nonFiniteRejected{true};
  bool ownerDspDeferred{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool fixedCapacity{true};
  bool capacityBound{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity &&
           amplitudeGainApplied && panBalanceApplied &&
           effectRoutingApplied && nonFiniteRejected && ownerDspDeferred &&
           transactionalSync && allocationFree && fixedCapacity &&
           capacityBound;
  }
};

struct Vsc32VoiceAudioJoinFrame {
  Vsc32EffectBusFrame buses{};
  float dryLeft{};
  float dryRight{};
  bool ownerDspDeferred{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && buses.valid() && std::isfinite(dryLeft) &&
           std::isfinite(dryRight) && ownerDspDeferred;
  }
};

class Vsc32VoiceAudioJoin final {
public:
  [[nodiscard]] static bool resolve(
      const float monoSample, const Vsc32VoiceRenderValueFrame& voice,
      Vsc32VoiceAudioJoinFrame& result) noexcept {
    result = {};
    if (!voice.valid() || !std::isfinite(monoSample)) return false;
    const auto pan = std::clamp(voice.request.controls.panPosition, 0.0F, 1.0F);
    const auto leftBalance =
        pan > 0.5F ? 1.0F - (pan - 0.5F) * 2.0F : 1.0F;
    const auto rightBalance = pan < 0.5F ? pan * 2.0F : 1.0F;
    result.dryLeft = monoSample * voice.amplitudeGain * leftBalance;
    result.dryRight = monoSample * voice.amplitudeGain * rightBalance;
    result.buses = {};
    if (!Vsc32EffectBusJoin::accumulate(result.dryLeft, result.dryRight,
                                         voice.effectValues.routing,
                                         result.buses)) {
      result = {};
      return false;
    }
    result.ownerDspDeferred = true;
    result.resolved = true;
    return result.valid();
  }
};

// Fixed-capacity consumer for the voice audio join. Samples are supplied by
// the prepared model and copied only as value results; no waveform pointers or
// containers cross this realtime boundary.
class Vsc32VoiceAudioJoinConsumer final {
public:
  static constexpr std::size_t capacity = Vsc32VoiceRenderValueConsumer::capacity;
  static_assert(capacity == Vsc32VoiceAudioJoinContract::nativeCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32VoiceRenderValueFrame> voices,
      const std::span<const float> samples) noexcept {
    if (voices.size() != samples.size() || voices.size() > capacity) return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < voices.size(); ++index) {
      if (!Vsc32VoiceAudioJoin::resolve(samples[index], voices[index],
                                         candidateFrames_[index]))
        return false;
    }
    frames_ = candidateFrames_;
    count_ = voices.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoiceAudioJoinFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoiceAudioJoinFrame, capacity> frames_{};
  std::array<Vsc32VoiceAudioJoinFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Composed prepared-sample-to-bus boundary.  This is intentionally a thin
// value-only adapter: descriptor/cursor validation and scalar PCM sampling are
// performed by Vsc32SampleReadJoin, then the resulting sample is handed to
// Vsc32VoiceAudioJoin.  It supplies a complete native topology without
// importing owner waveform containers or claiming owner DSP parity.
struct Vsc32VoiceSampleAudioJoinContract {
  static constexpr std::size_t nativeCapacity = Vsc32VoiceAllocator::capacity;
  bool descriptorCursorValidated{true};
  bool sampleReadBound{true};
  bool voiceAudioBound{true};
  bool cursorAdvanceBound{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool ownerDspDeferred{true};
  bool fixedCapacity{true};
  bool capacityBound{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return nativeCapacity == Vsc32VoiceAllocator::capacity &&
           descriptorCursorValidated && sampleReadBound && voiceAudioBound &&
           cursorAdvanceBound && transactionalSync && allocationFree &&
           ownerDspDeferred &&
           fixedCapacity && capacityBound;
  }
};

struct Vsc32VoiceSampleAudioJoinFrame {
  Vsc32SampleReadFrame sample{};
  Vsc32VoiceAudioJoinFrame audio{};
  bool ownerDspDeferred{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && sample.valid() && audio.valid() && ownerDspDeferred;
  }
};

class Vsc32VoiceSampleAudioJoin final {
public:
  [[nodiscard]] static bool resolve(
      const Vsc32SampleDescriptor& descriptor,
      const Vsc32SampleCursor& cursor,
      const std::span<const std::int8_t> pcm,
      const Vsc32VoiceRenderValueFrame& voice,
      Vsc32VoiceSampleAudioJoinFrame& result) noexcept {
    result = {};
    const auto sample = Vsc32SampleReadJoin::resolve(descriptor, cursor, pcm);
    if (!sample.valid() ||
        !Vsc32VoiceAudioJoin::resolve(sample.value, voice, result.audio))
      return false;
    result.sample = sample;
    result.ownerDspDeferred = true;
    result.resolved = true;
    return result.valid();
  }
};

// Fixed-capacity composed consumer for the prepared sample-to-bus boundary.
// Cursors and value frames refer to one caller-owned PCM span; each voice
// selects its descriptor by the resolved sample ordinal, so an unrelated
// descriptor cannot be silently joined at the realtime handoff.
class Vsc32VoiceSampleAudioJoinConsumer final {
public:
  static constexpr std::size_t capacity = Vsc32VoiceRenderValueConsumer::capacity;
  static_assert(capacity == Vsc32VoiceSampleAudioJoinContract::nativeCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32SampleDescriptor> descriptors,
      const std::span<const Vsc32SampleCursor> cursors,
      const std::span<const std::int8_t> pcm,
      const std::span<const Vsc32VoiceRenderValueFrame> voices) noexcept {
    if (cursors.size() != voices.size() || voices.size() > capacity)
      return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < voices.size(); ++index) {
      if (!voices[index].valid() ||
          voices[index].request.sampleIndex >= descriptors.size())
        return false;
      if (!Vsc32VoiceSampleAudioJoin::resolve(
              descriptors[voices[index].request.sampleIndex], cursors[index], pcm,
              voices[index], candidateFrames_[index]))
        return false;
    }
    frames_ = candidateFrames_;
    count_ = voices.size();
    return true;
  }

  // Resolve the current sample for every voice and advance each live cursor
  // exactly once. Resolution is transactional: no cursor mutates unless the
  // complete batch is valid, and an invalid batch leaves the prior committed
  // output and cursor phases untouched.
  [[nodiscard]] bool syncAndAdvance(
      const std::span<const Vsc32SampleDescriptor> descriptors,
      const std::span<Vsc32SampleCursor> cursors,
      const std::span<const std::int8_t> pcm,
      const std::span<const Vsc32VoiceRenderValueFrame> voices) noexcept {
    if (cursors.size() != voices.size() || voices.size() > capacity)
      return false;
    candidateFrames_.fill({});
    for (std::size_t index = 0U; index < voices.size(); ++index) {
      if (!voices[index].valid() ||
          voices[index].request.sampleIndex >= descriptors.size() ||
          !Vsc32VoiceSampleAudioJoin::resolve(
              descriptors[voices[index].request.sampleIndex], cursors[index],
              pcm, voices[index], candidateFrames_[index]))
        return false;
    }
    for (std::size_t index = 0U; index < voices.size(); ++index)
      cursors[index].advance();
    frames_ = candidateFrames_;
    count_ = voices.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32VoiceSampleAudioJoinFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32VoiceSampleAudioJoinFrame, capacity> frames_{};
  std::array<Vsc32VoiceSampleAudioJoinFrame, capacity> candidateFrames_{};
  std::size_t count_{};
};

// Post-reducer SysEx state frame.  This is intentionally distinct from the
// raw protocol message: mapped GS/GM writes expose the resulting value-only
// channel/global state, while the eventual audio renderer join remains a
// separate capability and cannot be inferred from address classification.
struct Vsc32SysExRendererFrameContract {
  bool mappedStateFrame{true};
  bool universalResetFrame{true};
  bool globalPartDrumClassification{true};
  bool targetMetadataForwarded{true};
  bool sourcePortBinding{true};
  bool rawProtocolNotForwarded{true};
  bool audioJoinDeferred{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return mappedStateFrame && universalResetFrame &&
           globalPartDrumClassification && targetMetadataForwarded &&
           sourcePortBinding &&
           rawProtocolNotForwarded &&
           audioJoinDeferred && allocationFree;
  }
};

struct Vsc32SysExRendererFrame {
  Vsc32SysExProjectionResult projection{};
  Vsc32SysExTargetFrame target{};
  Vsc32RendererControlFrame controls{};
  Vsc32GlobalControlFrame global{};
  bool stateFrameReady{};
  bool audioJoinDeferred{true};

  [[nodiscard]] bool valid() const noexcept {
    if (!projection.valid() || !target.valid() || !controls.valid() || !global.valid() ||
        controls.port != target.sourcePort ||
        !audioJoinDeferred)
      return false;
    const auto expectedTarget = makeVsc32SysExTargetFrame(
        projection, target.sourcePort, target.module);
    if (expectedTarget.kind != target.kind ||
        expectedTarget.partChannel != target.partChannel ||
        expectedTarget.drumMap != target.drumMap ||
        expectedTarget.drumNote != target.drumNote)
      return false;
    const auto mapped = projection.reducerAccepted &&
        projection.kind != Vsc32SysExProjectionKind::unsupported &&
        projection.kind != Vsc32SysExProjectionKind::universalRealtime &&
        projection.kind != Vsc32SysExProjectionKind::universalParameterList &&
        projection.kind != Vsc32SysExProjectionKind::universalScaleTuning;
    return stateFrameReady == mapped;
  }
};

class Vsc32SysExRendererJoin final {
public:
  [[nodiscard]] static Vsc32SysExRendererFrame resolve(
      const Vsc32SysExProjectionResult& projection,
      const Vsc32SysExTargetFrame& target,
      const Vsc32RendererControlFrame& controls,
      const Vsc32GlobalControlFrame& global) noexcept {
    Vsc32SysExRendererFrame result;
    result.projection = projection;
    result.target = target;
    result.controls = controls;
    result.global = global;
    result.stateFrameReady =
        projection.valid() && projection.reducerAccepted &&
        projection.kind != Vsc32SysExProjectionKind::unsupported &&
        projection.kind != Vsc32SysExProjectionKind::universalRealtime &&
        projection.kind != Vsc32SysExProjectionKind::universalParameterList &&
        projection.kind != Vsc32SysExProjectionKind::universalScaleTuning;
    return result;
  }

  [[nodiscard]] static Vsc32SysExRendererFrame resolve(
      const Vsc32SysExProjectionResult& projection,
      const Vsc32RendererControlFrame& controls,
      const Vsc32GlobalControlFrame& global) noexcept {
    return resolve(projection, makeVsc32SysExTargetFrame(projection, 0U, 0U),
                   controls, global);
  }
};

// A drum-addressed SysEx write has no MIDI channel in its GS address. Keep
// the resulting key state as a module/map/key value frame rather than
// fabricating a channel (or dropping the write before audio preparation).
struct Vsc32SysExDrumStateFrame {
  std::uint8_t module{};
  std::uint8_t drumMap{};
  std::uint8_t note{};
  GsDrumKeyState key{};
  bool stateReady{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return module < midiPortCount && drumMap < gsDrumMapCount &&
           note < gsDrumKeyCount && key.playNote < 128U &&
           key.level < 128U && key.assignGroup < 128U && key.pan < 128U &&
           key.reverbSend < 128U && key.chorusSend < 128U &&
           key.delaySend < 128U && stateReady;
  }
};

struct Vsc32SysExStateJoinContract {
  static constexpr std::size_t nativeCapacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  bool globalStateForwarded{true};
  bool partStateForwarded{true};
  bool partProjectionMaterialized{true};
  bool partProjectionConsumer{true};
  bool drumStateForwarded{true};
  bool drumProjectionConsumer{true};
  bool sampleOffsetsForwarded{true};
  bool consumerOffsetOrderGuard{true};
  bool resetStateForwarded{true};
  bool targetMetadataRequired{true};
  bool rawProtocolNotForwarded{true};
  bool audioJoinDeferred{true};
  bool transactionalProjectionConsumers{true};
  bool allocationFree{true};
  bool projectionCapacityBound{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return globalStateForwarded && partStateForwarded &&
           partProjectionMaterialized && partProjectionConsumer &&
           drumStateForwarded && drumProjectionConsumer &&
           sampleOffsetsForwarded && consumerOffsetOrderGuard &&
           resetStateForwarded && targetMetadataRequired &&
           rawProtocolNotForwarded && audioJoinDeferred &&
           transactionalProjectionConsumers && allocationFree &&
           nativeCapacity == Vsc32EventSchedulerContract::shortQueueCapacity &&
           projectionCapacityBound;
  }
};

struct Vsc32SysExStateJoinResult {
  Vsc32SysExRendererFrame renderer{};
  Vsc32SysExDrumStateFrame drum{};
  bool drumStateReady{};

  [[nodiscard]] bool valid() const noexcept {
    if (!renderer.valid()) return false;
    if (renderer.target.kind == Vsc32SysExTargetKind::drum)
      return drumStateReady && drum.valid();
    return !drumStateReady;
  }
};

class Vsc32SysExStateJoin final {
 public:
  // Materialize a part-addressed write into caller-owned pointer-free storage.
  // Keeping the output external preserves the compact timeline result while
  // still making the complete part projection available to an ADEL consumer.
  [[nodiscard]] static bool materializePartProjection(
      const Vsc32SysExRendererFrame& renderer, const GsDeviceState& state,
      Vsc32PartRenderProjection& projection) noexcept {
    projection = {};
    if (!renderer.valid() ||
        renderer.target.kind != Vsc32SysExTargetKind::part)
      return false;
    projection = captureVsc32PartProjection(
        state.part(renderer.target.module, renderer.target.partChannel));
    return projection.valid();
  }

  [[nodiscard]] static Vsc32SysExStateJoinResult resolve(
      const Vsc32SysExRendererFrame& renderer,
      const GsDeviceState& state) noexcept {
    Vsc32SysExStateJoinResult result;
    result.renderer = renderer;
    if (!renderer.valid()) return result;
    const auto& target = renderer.target;
    if (target.kind == Vsc32SysExTargetKind::drum) {
      result.drum.module = target.module;
      result.drum.drumMap = target.drumMap;
      result.drum.note = target.drumNote;
      result.drum.key = state.module(target.module)
          .drumMaps[target.drumMap]
          .keys[target.drumNote];
      result.drum.stateReady = true;
      result.drumStateReady = true;
    }
    return result;
  }
};

// Fixed-capacity consumer for part-addressed SysEx projections.  The state
// join result stays compact for timeline storage; this side table materializes
// each addressed part against the post-event GS snapshot without pointers or
// heap work.  Callers append only part-targeted renderer frames.
class Vsc32SysExPartProjectionConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  static_assert(capacity == Vsc32SysExStateJoinContract::nativeCapacity);

  [[nodiscard]] bool append(const Vsc32SysExRendererFrame& renderer,
                            const GsDeviceState& state,
                            const std::uint32_t sampleOffset = 0U) noexcept {
    if (count_ >= capacity || !renderer.valid() ||
        renderer.target.kind != Vsc32SysExTargetKind::part ||
        (count_ != 0U && sampleOffset < sampleOffsets_[count_ - 1U]))
      return false;
    Vsc32PartRenderProjection projection;
    if (!Vsc32SysExStateJoin::materializePartProjection(renderer, state,
                                                        projection))
      return false;
    projections_[count_] = projection;
    targets_[count_] = renderer.target;
    sampleOffsets_[count_] = sampleOffset;
    ++count_;
    return true;
  }

  // Replace the complete part-projection batch only after every addressed
  // frame has been validated and materialized.  This keeps a malformed or
  // out-of-order SysEx batch from exposing a partially replaced snapshot.
  [[nodiscard]] bool sync(
      const std::span<const Vsc32SysExRendererFrame> renderers,
      const GsDeviceState& state,
      const std::span<const std::uint32_t> sampleOffsets) noexcept {
    if (renderers.size() != sampleOffsets.size() ||
        renderers.size() > capacity)
      return false;
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < renderers.size(); ++index) {
      if (!renderers[index].valid() ||
          renderers[index].target.kind != Vsc32SysExTargetKind::part ||
          (!first && sampleOffsets[index] < previousOffset) ||
          !Vsc32SysExStateJoin::materializePartProjection(
              renderers[index], state, candidateProjections_[index]))
        return false;
      candidateTargets_[index] = renderers[index].target;
      candidateSampleOffsets_[index] = sampleOffsets[index];
      previousOffset = sampleOffsets[index];
      first = false;
    }
    projections_ = candidateProjections_;
    targets_ = candidateTargets_;
    sampleOffsets_ = candidateSampleOffsets_;
    count_ = renderers.size();
    return true;
  }

  void reset() noexcept {
    projections_.fill({});
    targets_.fill({});
    sampleOffsets_.fill(0U);
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && projections_[index].valid() &&
           targets_[index].valid() &&
           targets_[index].kind == Vsc32SysExTargetKind::part;
  }
  [[nodiscard]] const Vsc32PartRenderProjection& projection(
      const std::size_t index) const noexcept {
    return projections_[index < capacity ? index : 0U];
  }
  [[nodiscard]] const Vsc32SysExTargetFrame& target(
      const std::size_t index) const noexcept {
    return targets_[index < capacity ? index : 0U];
  }
  [[nodiscard]] std::uint32_t sampleOffset(
      const std::size_t index) const noexcept {
    return sampleOffsets_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32PartRenderProjection, capacity> projections_{};
  std::array<Vsc32SysExTargetFrame, capacity> targets_{};
  std::array<std::uint32_t, capacity> sampleOffsets_{};
  std::array<Vsc32PartRenderProjection, capacity> candidateProjections_{};
  std::array<Vsc32SysExTargetFrame, capacity> candidateTargets_{};
  std::array<std::uint32_t, capacity> candidateSampleOffsets_{};
  std::size_t count_{};
};

// Fixed-capacity consumer for drum-addressed SysEx projections.  Drum GS
// writes have no MIDI channel, so retain the module/map/key identity together
// with the post-reducer key state instead of forcing it through a part frame.
class Vsc32SysExDrumProjectionConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  static_assert(capacity == Vsc32SysExStateJoinContract::nativeCapacity);

  [[nodiscard]] bool append(
      const Vsc32SysExStateJoinResult& state,
      const std::uint32_t sampleOffset = 0U) noexcept {
    if (count_ >= capacity || !state.valid() || !state.drumStateReady ||
        state.renderer.target.kind != Vsc32SysExTargetKind::drum ||
        (count_ != 0U && sampleOffset < sampleOffsets_[count_ - 1U]))
      return false;
    frames_[count_] = state.drum;
    targets_[count_] = state.renderer.target;
    sampleOffsets_[count_] = sampleOffset;
    ++count_;
    return true;
  }

  // Transactional replacement for a complete drum-projection batch.  The
  // source state joins and their module/map/key identities are copied into
  // local fixed storage first; rejected input leaves the prior batch intact.
  [[nodiscard]] bool sync(
      const std::span<const Vsc32SysExStateJoinResult> states,
      const std::span<const std::uint32_t> sampleOffsets) noexcept {
    if (states.size() != sampleOffsets.size() || states.size() > capacity)
      return false;
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < states.size(); ++index) {
      if (!states[index].valid() || !states[index].drumStateReady ||
          states[index].renderer.target.kind != Vsc32SysExTargetKind::drum ||
          (!first && sampleOffsets[index] < previousOffset))
        return false;
      candidateFrames_[index] = states[index].drum;
      candidateTargets_[index] = states[index].renderer.target;
      candidateSampleOffsets_[index] = sampleOffsets[index];
      previousOffset = sampleOffsets[index];
      first = false;
    }
    frames_ = candidateFrames_;
    targets_ = candidateTargets_;
    sampleOffsets_ = candidateSampleOffsets_;
    count_ = states.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    targets_.fill({});
    sampleOffsets_.fill(0U);
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid() &&
           targets_[index].valid() &&
           targets_[index].kind == Vsc32SysExTargetKind::drum;
  }
  [[nodiscard]] const Vsc32SysExDrumStateFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }
  [[nodiscard]] const Vsc32SysExTargetFrame& target(
      const std::size_t index) const noexcept {
    return targets_[index < capacity ? index : 0U];
  }
  [[nodiscard]] std::uint32_t sampleOffset(
      const std::size_t index) const noexcept {
    return sampleOffsets_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32SysExDrumStateFrame, capacity> frames_{};
  std::array<Vsc32SysExTargetFrame, capacity> targets_{};
  std::array<std::uint32_t, capacity> sampleOffsets_{};
  std::array<Vsc32SysExDrumStateFrame, capacity> candidateFrames_{};
  std::array<Vsc32SysExTargetFrame, capacity> candidateTargets_{};
  std::array<std::uint32_t, capacity> candidateSampleOffsets_{};
  std::size_t count_{};
};

// Fixed value-only SysEx state handoff.  The timeline consumer can publish
// mapped global/part/drum/reset state without retaining raw protocol buffers;
// eventual audible SysEx consumption remains explicitly deferred.
struct Vsc32SysExValueContract {
  static constexpr std::size_t nativeCapacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  bool mappedStateForwarded{true};
  bool targetMetadataForwarded{true};
  bool drumStateForwarded{true};
  bool resetStateForwarded{true};
  bool rawProtocolNotForwarded{true};
  bool audioJoinDeferred{true};
  bool sampleOffsetsForwarded{true};
  bool offsetOrderGuarded{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool capacityBound{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return mappedStateForwarded && targetMetadataForwarded &&
           drumStateForwarded && resetStateForwarded &&
           rawProtocolNotForwarded && audioJoinDeferred &&
           sampleOffsetsForwarded && offsetOrderGuarded && transactionalSync &&
           allocationFree &&
           nativeCapacity == Vsc32EventSchedulerContract::shortQueueCapacity &&
           capacityBound;
  }
};

struct Vsc32SysExValueFrame {
  Vsc32SysExStateJoinResult state{};
  std::uint32_t sampleOffset{};
  bool audioJoinDeferred{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && state.valid() && audioJoinDeferred &&
           state.renderer.audioJoinDeferred;
  }
};

class Vsc32SysExValueJoin final {
public:
  [[nodiscard]] static Vsc32SysExValueFrame resolve(
      const Vsc32SysExStateJoinResult& state,
      const std::uint32_t sampleOffset = 0U) noexcept {
    Vsc32SysExValueFrame result;
    if (!state.valid()) return result;
    result.state = state;
    result.sampleOffset = sampleOffset;
    result.audioJoinDeferred = true;
    result.resolved = true;
    return result;
  }
};

class Vsc32SysExValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  static_assert(capacity == Vsc32SysExValueContract::nativeCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32SysExValueFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < frames.size(); ++index) {
      if (!frames[index].valid()) return false;
      if (!first && frames[index].sampleOffset < previousOffset) return false;
      previousOffset = frames[index].sampleOffset;
      first = false;
    }
    frames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index) {
      frames_[index] = frames[index];
    }
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32SysExValueFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32SysExValueFrame, capacity> frames_{};
  std::size_t count_{};
};

// Typed SysEx audio dispatch is deliberately narrower than protocol
// classification. Global GS/GM writes and reset boundaries are consumed by
// the ADEL global timeline/mix path; part and drum writes remain value-only
// until a native voice join exists. Keeping that distinction executable
// prevents a state projection from being mistaken for audible parity.
enum class Vsc32SysExAudioDispatchKind : std::uint8_t {
  invalid,
  globalMix,
  resetBoundary,
  deferredPart,
  deferredDrum,
  deferredMixed,
  deferredUniversalRealtime,
  deferredUniversalParameterList,
  deferredUniversalScaleTuning,
  unsupported,
};

struct Vsc32SysExAudioJoinContract {
  static constexpr std::size_t nativeCapacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  bool globalMixConsumed{true};
  bool resetBoundaryConsumed{true};
  bool partStateDeferred{true};
  bool drumStateDeferred{true};
  bool mixedStateDeferred{true};
  bool universalRealtimeDeferred{true};
  bool universalParameterListDeferred{true};
  bool universalScaleTuningDeferred{true};
  bool unsupportedReported{true};
  bool rawProtocolNotForwarded{true};
  bool dispatchSampleOffsets{true};
  bool dispatchOffsetOrderGuard{true};
  bool transactionalSync{true};
  bool allocationFree{true};
  bool capacityBound{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return globalMixConsumed && resetBoundaryConsumed &&
           partStateDeferred && drumStateDeferred && mixedStateDeferred &&
           universalRealtimeDeferred && unsupportedReported &&
           universalParameterListDeferred &&
           universalScaleTuningDeferred &&
           rawProtocolNotForwarded &&
           dispatchSampleOffsets && dispatchOffsetOrderGuard && allocationFree &&
           transactionalSync &&
           nativeCapacity == Vsc32EventSchedulerContract::shortQueueCapacity &&
           capacityBound;
  }
};

struct Vsc32SysExAudioDispatchFrame {
  Vsc32SysExAudioDispatchKind kind{
      Vsc32SysExAudioDispatchKind::invalid};
  Vsc32SysExTargetFrame target{};
  std::uint32_t sampleOffset{};
  bool audioReady{};
  bool deferred{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto kindValid = static_cast<std::uint8_t>(kind) <=
        static_cast<std::uint8_t>(Vsc32SysExAudioDispatchKind::unsupported);
    if (!kindValid || !target.valid()) return false;
    switch (kind) {
      case Vsc32SysExAudioDispatchKind::globalMix:
        return target.kind == Vsc32SysExTargetKind::global && audioReady &&
               !deferred;
      case Vsc32SysExAudioDispatchKind::resetBoundary:
        return target.kind == Vsc32SysExTargetKind::reset && audioReady &&
               !deferred;
      case Vsc32SysExAudioDispatchKind::deferredPart:
        return target.kind == Vsc32SysExTargetKind::part && !audioReady &&
               deferred;
      case Vsc32SysExAudioDispatchKind::deferredDrum:
        return target.kind == Vsc32SysExTargetKind::drum && !audioReady &&
               deferred;
      case Vsc32SysExAudioDispatchKind::deferredMixed:
        return target.kind == Vsc32SysExTargetKind::mixed && !audioReady &&
               deferred;
      case Vsc32SysExAudioDispatchKind::deferredUniversalRealtime:
        return target.kind == Vsc32SysExTargetKind::global && !audioReady &&
               deferred;
      case Vsc32SysExAudioDispatchKind::deferredUniversalParameterList:
        return target.kind == Vsc32SysExTargetKind::global && !audioReady &&
               deferred;
      case Vsc32SysExAudioDispatchKind::deferredUniversalScaleTuning:
        return target.kind == Vsc32SysExTargetKind::global && !audioReady &&
               deferred;
      case Vsc32SysExAudioDispatchKind::unsupported:
        return target.kind == Vsc32SysExTargetKind::none && !audioReady &&
               deferred;
      case Vsc32SysExAudioDispatchKind::invalid:
        return false;
    }
    return false;
  }
};

class Vsc32SysExAudioDispatchPolicy final {
public:
  [[nodiscard]] static Vsc32SysExAudioDispatchFrame classify(
      const Vsc32SysExStateJoinResult& state) noexcept {
    Vsc32SysExAudioDispatchFrame result;
    if (!state.valid()) return result;
    result.target = state.renderer.target;
    if (state.renderer.projection.kind ==
        Vsc32SysExProjectionKind::universalRealtime) {
      result.kind =
          Vsc32SysExAudioDispatchKind::deferredUniversalRealtime;
      result.deferred = true;
      return result;
    }
    if (state.renderer.projection.kind ==
        Vsc32SysExProjectionKind::universalParameterList) {
      result.kind =
          Vsc32SysExAudioDispatchKind::deferredUniversalParameterList;
      result.deferred = true;
      return result;
    }
    if (state.renderer.projection.kind ==
        Vsc32SysExProjectionKind::universalScaleTuning) {
      result.kind =
          Vsc32SysExAudioDispatchKind::deferredUniversalScaleTuning;
      result.deferred = true;
      return result;
    }
    switch (result.target.kind) {
      case Vsc32SysExTargetKind::global:
        result.kind = Vsc32SysExAudioDispatchKind::globalMix;
        result.audioReady = true;
        break;
      case Vsc32SysExTargetKind::reset:
        result.kind = Vsc32SysExAudioDispatchKind::resetBoundary;
        result.audioReady = true;
        break;
      case Vsc32SysExTargetKind::part:
        result.kind = Vsc32SysExAudioDispatchKind::deferredPart;
        result.deferred = true;
        break;
      case Vsc32SysExTargetKind::drum:
        result.kind = Vsc32SysExAudioDispatchKind::deferredDrum;
        result.deferred = true;
        break;
      case Vsc32SysExTargetKind::mixed:
        result.kind = Vsc32SysExAudioDispatchKind::deferredMixed;
        result.deferred = true;
        break;
      case Vsc32SysExTargetKind::none:
        result.kind = Vsc32SysExAudioDispatchKind::unsupported;
        result.deferred = true;
        break;
    }
    return result;
  }
};

// Fixed-capacity consumer for the typed SysEx audio-dispatch decision. The
// consumer stores metadata only; globalMix/resetBoundary frames are executed
// by the timeline consumers, while deferred frames remain explicit.
class Vsc32SysExAudioDispatchConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  static_assert(capacity == Vsc32SysExAudioJoinContract::nativeCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32SysExAudioDispatchFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < frames.size(); ++index) {
      if (!frames[index].valid()) return false;
      if (!first && frames[index].sampleOffset < previousOffset) return false;
      previousOffset = frames[index].sampleOffset;
      first = false;
    }
    frames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index) {
      frames_[index] = frames[index];
    }
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32SysExAudioDispatchFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32SysExAudioDispatchFrame, capacity> frames_{};
  std::size_t count_{};
};

// Typed SysEx-to-voice joins.  A part-addressed write already carries the
// complete post-reducer control frame, while a drum-addressed write carries a
// map/key frame without inventing a MIDI channel.  These joins bind those
// targets to the next native voice request; waveform lookup and private DSP
// remain explicitly outside the ADEL boundary.
struct Vsc32SysExVoiceJoinContract {
  static constexpr std::size_t nativeCapacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  bool partVoiceRequestBound{true};
  bool drumVoiceRequestBound{true};
  bool sourcePortBound{true};
  bool sourceChannelBound{true};
  bool targetMetadataRequired{true};
  bool audioJoinDeferred{true};
  bool allocationFree{true};
  bool transactionalSync{true};
  bool sampleOffsetsForwarded{true};
  bool offsetOrderGuarded{true};
  bool capacityBound{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return partVoiceRequestBound && drumVoiceRequestBound &&
           sourcePortBound && sourceChannelBound && targetMetadataRequired &&
           audioJoinDeferred && allocationFree && transactionalSync &&
           sampleOffsetsForwarded && offsetOrderGuarded && capacityBound &&
           nativeCapacity == Vsc32EventSchedulerContract::shortQueueCapacity;
  }
};

struct Vsc32SysExPartVoiceFrame {
  Vsc32SysExTargetFrame target{};
  Vsc32VoiceRenderRequest request{};
  std::uint32_t sampleOffset{};
  bool audioJoinDeferred{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && audioJoinDeferred && target.valid() &&
           target.kind == Vsc32SysExTargetKind::part && request.valid() &&
           request.port == target.sourcePort &&
           request.channel == target.partChannel &&
           request.lifecycle != Vsc32VoiceLifecycle::free;
  }
};

struct Vsc32SysExDrumVoiceFrame {
  Vsc32SysExTargetFrame target{};
  Vsc32DrumVoiceValueFrame voice{};
  std::uint32_t sampleOffset{};
  bool audioJoinDeferred{true};
  bool resolved{};

  [[nodiscard]] bool valid() const noexcept {
    return resolved && audioJoinDeferred && target.valid() &&
           target.kind == Vsc32SysExTargetKind::drum && voice.valid() &&
           voice.sampleOffset == sampleOffset &&
           voice.renderer.audioJoinDeferred;
  }
};

class Vsc32SysExVoiceJoin final {
public:
  [[nodiscard]] static Vsc32SysExPartVoiceFrame resolvePart(
      const Vsc32SysExRendererFrame& renderer,
      const Vsc32VoiceStateContract& voice,
      const std::uint32_t sampleOffset = 0U) noexcept {
    Vsc32SysExPartVoiceFrame result;
    if (!renderer.valid() || renderer.target.kind != Vsc32SysExTargetKind::part ||
        !voice.valid() || voice.lifecycle == Vsc32VoiceLifecycle::free ||
        voice.port != renderer.target.sourcePort ||
        voice.channel != renderer.target.partChannel)
      return result;
    const auto frame = captureVsc32VoiceRenderFrame(voice, renderer.controls);
    result.request = Vsc32VoiceRenderJoin::resolve(frame, renderer.global);
    if (!result.request.valid() || result.request.lifecycle == Vsc32VoiceLifecycle::free)
      return {};
    result.target = renderer.target;
    result.sampleOffset = sampleOffset;
    result.resolved = true;
    return result;
  }

  [[nodiscard]] static Vsc32SysExDrumVoiceFrame resolveDrum(
      const Vsc32SysExStateJoinResult& state,
      const std::uint8_t sourcePort, const std::uint8_t sourceChannel,
      const std::uint8_t velocity, const Vsc32GlobalControlFrame& global,
      const std::uint32_t sampleOffset = 0U) noexcept {
    Vsc32SysExDrumVoiceFrame result;
    if (!state.valid() || !state.drumStateReady ||
        state.renderer.target.kind != Vsc32SysExTargetKind::drum ||
        sourcePort >= midiPortCount || sourceChannel >= midiChannelCount ||
        sourcePort != state.renderer.target.sourcePort || velocity == 0U ||
        !global.valid())
      return result;
    const auto& target = state.renderer.target;
    Vsc32DrumKeyProjection key;
    key.sourcePort = sourcePort;
    key.channel = sourceChannel;
    key.rhythmMap = static_cast<std::uint8_t>(target.drumMap + 1U);
    key.note = target.drumNote;
    key.overrideMask = state.drum.key.overrideMask;
    key.playNote = state.drum.key.playNote;
    key.pitchCoarse = state.drum.key.pitchCoarse;
    key.level = state.drum.key.level;
    key.assignGroup = state.drum.key.assignGroup;
    key.pan = state.drum.key.pan;
    key.reverbSend = state.drum.key.reverbSend;
    key.chorusSend = state.drum.key.chorusSend;
    key.delaySend = state.drum.key.delaySend;
    key.receiveNoteOff = state.drum.key.receiveNoteOff;
    key.receiveNoteOn = state.drum.key.receiveNoteOn;
    const auto resolution = Vsc32DrumVoiceResolver::resolve(key, velocity);
    result.voice = Vsc32DrumVoiceValueJoin::resolve(
        resolution, global, sampleOffset);
    if (!result.voice.valid()) return {};
    result.target = target;
    result.sampleOffset = sampleOffset;
    result.resolved = true;
    return result;
  }
};

// Tagged, pointer-free voice handoff for addressed SysEx writes.  Keeping
// part and drum payloads in one fixed frame lets a timeline consumer preserve
// FIFO/sample-offset ordering without treating a drum map as a MIDI channel.
enum class Vsc32SysExVoiceKind : std::uint8_t {
  invalid,
  part,
  drum,
};

struct Vsc32SysExVoiceFrame {
  Vsc32SysExVoiceKind kind{Vsc32SysExVoiceKind::invalid};
  Vsc32SysExTargetFrame target{};
  Vsc32VoiceRenderRequest partRequest{};
  Vsc32DrumVoiceValueFrame drumVoice{};
  std::uint32_t sampleOffset{};
  bool audioJoinDeferred{true};

  [[nodiscard]] bool valid() const noexcept {
    if (!target.valid() || !audioJoinDeferred) return false;
    switch (kind) {
      case Vsc32SysExVoiceKind::part:
        return target.kind == Vsc32SysExTargetKind::part &&
               partRequest.valid() &&
               partRequest.port == target.sourcePort &&
               partRequest.channel == target.partChannel &&
               partRequest.lifecycle != Vsc32VoiceLifecycle::free;
      case Vsc32SysExVoiceKind::drum:
        return target.kind == Vsc32SysExTargetKind::drum &&
               drumVoice.valid() && drumVoice.sampleOffset == sampleOffset;
      case Vsc32SysExVoiceKind::invalid:
        return false;
    }
    return false;
  }

  [[nodiscard]] static Vsc32SysExVoiceFrame fromPart(
      const Vsc32SysExPartVoiceFrame& frame) noexcept {
    Vsc32SysExVoiceFrame result;
    if (!frame.valid()) return result;
    result.kind = Vsc32SysExVoiceKind::part;
    result.target = frame.target;
    result.partRequest = frame.request;
    result.sampleOffset = frame.sampleOffset;
    result.audioJoinDeferred = frame.audioJoinDeferred;
    return result;
  }

  [[nodiscard]] static Vsc32SysExVoiceFrame fromDrum(
      const Vsc32SysExDrumVoiceFrame& frame) noexcept {
    Vsc32SysExVoiceFrame result;
    if (!frame.valid()) return result;
    result.kind = Vsc32SysExVoiceKind::drum;
    result.target = frame.target;
    result.drumVoice = frame.voice;
    result.sampleOffset = frame.sampleOffset;
    result.audioJoinDeferred = frame.audioJoinDeferred;
    return result;
  }
};

class Vsc32SysExVoiceValueConsumer final {
public:
  static constexpr std::size_t capacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;
  static_assert(capacity == Vsc32SysExVoiceJoinContract::nativeCapacity);

  [[nodiscard]] bool sync(
      const std::span<const Vsc32SysExVoiceFrame> frames) noexcept {
    if (frames.size() > capacity) return false;
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < frames.size(); ++index) {
      if (!frames[index].valid()) return false;
      if (!first && frames[index].sampleOffset < previousOffset) return false;
      previousOffset = frames[index].sampleOffset;
      first = false;
    }
    frames_.fill({});
    for (std::size_t index = 0U; index < frames.size(); ++index)
      frames_[index] = frames[index];
    count_ = frames.size();
    return true;
  }

  void reset() noexcept {
    frames_.fill({});
    count_ = 0U;
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool ready(const std::size_t index) const noexcept {
    return index < count_ && frames_[index].valid();
  }
  [[nodiscard]] const Vsc32SysExVoiceFrame& frame(
      const std::size_t index) const noexcept {
    return frames_[index < capacity ? index : 0U];
  }

private:
  std::array<Vsc32SysExVoiceFrame, capacity> frames_{};
  std::size_t count_{};
};

// Allocation-free state-to-renderer bridge. The reducer remains the owner of
// protocol semantics; this cache snapshots its complete per-part projection at
// event boundaries so a renderer can consume immutable values without taking a
// dependency on GsDeviceState internals or owner handles.
class Vsc32RealtimeProjectionCache final {
public:
  Vsc32RealtimeProjectionCache() noexcept {
    for (auto& transition : effectTransitions_) transition.reset();
    syncAll();
  }

  void reset(const MidiResetMode mode = MidiResetMode::gs) noexcept {
    state_.reset(mode);
    rawPendingBankLsb_.fill(0U);
    voiceAllocator_.reset();
    nextNoteId_ = 0U;
    lastSysExProjection_ = {};
    for (auto& transition : effectTransitions_) transition.reset();
    syncAll();
  }

  // The GS reducer has no wall clock.  Keep the GM1 quiet interval on the
  // ADEL-facing projection boundary so an external scheduler can advance it
  // without reaching into reducer internals or allocating on the audio path.
  void advanceTimeMs(const std::uint32_t elapsedMs) noexcept {
    state_.advanceTimeMs(elapsedMs);
  }

  [[nodiscard]] bool gm1ResetGuardActive() const noexcept {
    return state_.gm1ResetGuardActive();
  }

  [[nodiscard]] std::uint32_t gm1ResetGuardRemainingMs() const noexcept {
    return state_.gm1ResetGuardRemainingMs();
  }

  [[nodiscard]] MidiApplyResult applyEvent(
      const std::size_t sourcePort, const RenderEvent& event) noexcept {
    if (sourcePort >= midiPortCount || event.sourcePort != sourcePort)
      return MidiApplyResult::invalid;
    // This cache is a public ADEL-facing entry point as well as the timeline's
    // reducer backend. Preflight event shape before touching diagnostic bytes,
    // pending bank evidence, or reducer state so a direct malformed caller
    // cannot mutate a partially accepted projection.
    if (event.type == EventType::midi1) {
      if (event.midiSize > event.midi.size() ||
          !Vsc32Midi1MessageContract::valid(
              std::span<const std::uint8_t>{event.midi}.first(
                  event.midiSize)))
        return MidiApplyResult::invalid;
    } else if (event.type == EventType::sysex) {
      if (event.sysex.empty() ||
          event.sysex.size() > Vsc32EventSchedulerContract::longMessageBytes ||
          !classifyVsc32SysEx(event.sysex).valid())
        return MidiApplyResult::invalid;
    } else {
      return MidiApplyResult::invalid;
    }
    // GM1 System-On requires a documented 50 ms quiet interval.  Keep this
    // guard at the VSC32 ADEL boundary so the native projection and any
    // delegated renderer agree: reset messages may restart the interval, but
    // ordinary MIDI/SysEx traffic is ignored until the sample-time clock has
    // expired it.
    if (state_.gm1ResetGuardActive() &&
        !Vsc32ResetBoundaryPlanner::isResetEvent(event)) {
      lastSysExProjection_ = {};
      syncAll();
      return MidiApplyResult::ignored;
    }
    if (event.type == EventType::sysex)
      lastSysExProjection_ = classifyVsc32SysEx(event.sysex);
    else
      lastSysExProjection_ = {};
    // Universal-real-time 04 controls and universal 08/08 scale tuning pass
    // through the reducer's native global/per-part state slots. Their final
    // voice/audio conversion remains a separate dispatch concern.
    const auto effectModule = moduleForPort(sourcePort);
    const auto beforeEffects = state_.global(effectModule);
    auto stateEvent = event;
    const auto midi1ChannelMode = event.type == EventType::midi1 &&
        event.midiSize >= 3U && (event.midi[0] & 0xf0U) == 0xb0U &&
        event.midi[1] >= 124U && event.midi[1] <= 127U;
    // VSC's manual gives channel-mode messages device-specific side effects:
    // Omni Off/On release notes, while Mono/Poly perform All Sounds Off plus a
    // mode change. Keep the incoming wire event in the timeline receipt, but
    // feed the reducer/lifecycle plane the documented effective action.
    if (midi1ChannelMode && event.midi[1] == 125U) {
      stateEvent.midi[1] = 123U;
      stateEvent.midi[2] = 0U;
    }
    const auto midi1BankLsb = event.type == EventType::midi1 &&
        event.midiSize >= 3U && (event.midi[0] & 0xf0U) == 0xb0U &&
        event.midi[1] == 32U;
    if (midi1BankLsb) {
      // Preserve the received byte in the VSC-facing evidence projection, but
      // feed the shared reducer the documented effective value (00H). The
      // route is computed before normalization so per-part receive masks and
      // source-port/module ownership still decide which pending latch changes.
      const auto route = Vsc32ReceiveChannelRouter::resolve(
          state_, sourcePort,
          static_cast<std::size_t>(event.midi[0] & 0x0fU), event);
      if (route.valid() && !route.empty()) {
        for (std::size_t target = 0U; target < midiChannelCount; ++target) {
          if (route.targets(target))
            rawPendingBankLsb_[sourcePort * midiChannelCount + target] =
                event.midi[2];
        }
      }
      stateEvent.midi[2] = 0U;
    }
    auto result = state_.applyEvent(sourcePort, stateEvent);
    if (result == MidiApplyResult::reset) {
      rawPendingBankLsb_.fill(0U);
      voiceAllocator_.reset();
      nextNoteId_ = 0U;
      for (auto& transition : effectTransitions_) transition.reset();
    } else if (result != MidiApplyResult::invalid &&
               result != MidiApplyResult::unsupported) {
      applyVoiceLifecycleEvent(sourcePort, stateEvent);
      // CC124 changes the mode to Omni Off and also performs All Notes Off.
      // CC126/127 change mode and perform All Sounds Off; the latter dominates
      // the accompanying note release at the lifecycle boundary.
      if (midi1ChannelMode && event.midi[1] == 124U) {
        auto allNotesOff = event;
        allNotesOff.midi[1] = 123U;
        allNotesOff.midi[2] = 0U;
        const auto sideEffect = state_.applyEvent(sourcePort, allNotesOff);
        if (sideEffect != MidiApplyResult::invalid &&
            sideEffect != MidiApplyResult::unsupported) {
          applyVoiceLifecycleEvent(sourcePort, allNotesOff);
          if (sideEffect == MidiApplyResult::changed)
            result = MidiApplyResult::changed;
        }
      } else if (midi1ChannelMode &&
                 (event.midi[1] == 126U || event.midi[1] == 127U)) {
        auto allSoundsOff = event;
        allSoundsOff.midi[1] = 120U;
        allSoundsOff.midi[2] = 0U;
        const auto sideEffect = state_.applyEvent(sourcePort, allSoundsOff);
        if (sideEffect != MidiApplyResult::invalid &&
            sideEffect != MidiApplyResult::unsupported) {
          applyVoiceLifecycleEvent(sourcePort, allSoundsOff);
          if (sideEffect == MidiApplyResult::changed)
            result = MidiApplyResult::changed;
        }
      }
      const auto& afterEffects = state_.global(effectModule);
      if (beforeEffects.reverb != afterEffects.reverb ||
          beforeEffects.chorus != afterEffects.chorus ||
          beforeEffects.delay != afterEffects.delay ||
          beforeEffects.eq != afterEffects.eq)
        effectTransitions_[effectModule].requestParameterChange();
    }
    syncAll();
    return result;
  }

  [[nodiscard]] bool setReceiveMask(const std::size_t port,
                                    const std::size_t channel,
                                    const MidiReceiveMask mask,
                                    const bool enabled) noexcept {
    if (!state_.setReceiveMask(port, channel, mask, enabled)) return false;
    syncAll();
    return true;
  }

  // Bind the configured Performance-page ceiling to the fixed native voice
  // pool. Values above the 64-slot native pool are accepted as owner settings
  // but intentionally clamp to the available ADEL realtime capacity.
  [[nodiscard]] bool setPolyphonyLimit(const std::uint16_t limit) noexcept {
    const auto effective = std::min<std::uint16_t>(
        limit, static_cast<std::uint16_t>(Vsc32VoiceAllocator::capacity));
    if (!voiceAllocator_.setPolyphonyLimit(effective)) return false;
    syncAll();
    return true;
  }

  [[nodiscard]] std::size_t polyphonyLimit() const noexcept {
    return voiceAllocator_.polyphonyLimit();
  }

  [[nodiscard]] bool selectSoundSet(const Vsc32SoundSet next) noexcept {
    if (!soundSet_.select(next, state_)) return false;
    rawPendingBankLsb_.fill(0U);
    voiceAllocator_.reset();
    nextNoteId_ = 0U;
    syncAll();
    return true;
  }

  [[nodiscard]] Vsc32SoundSet selectedSoundSet() const noexcept {
    return soundSet_.active;
  }

  [[nodiscard]] std::uint64_t soundSetResetGeneration() const noexcept {
    return soundSet_.resetGeneration;
  }

  // Selecting a Performance preset is configuration state.  Its documented
  // identity is retained here, while the numeric preset payload is supplied
  // and applied off the realtime path by the host.
  [[nodiscard]] bool selectPerformancePreset(
      const Vsc32PerformancePresetId next) noexcept {
    return performancePreset_.select(next);
  }

  [[nodiscard]] Vsc32PerformancePresetId selectedPerformancePreset()
      const noexcept {
    return performancePreset_.active;
  }

  [[nodiscard]] std::uint64_t performancePresetSelectionGeneration()
      const noexcept {
    return performancePreset_.selectionGeneration;
  }

  [[nodiscard]] const Vsc32PartRenderProjection& projection(
      const std::size_t port, const std::size_t channel) const noexcept {
    const auto index = (port < midiPortCount ? port : 0U) * midiChannelCount +
                       (channel < midiChannelCount ? channel : 0U);
    return projections_[index];
  }

  [[nodiscard]] Vsc32RendererControlFrame controlFrame(
      const std::size_t port, const std::size_t channel) const noexcept {
    const auto effectivePort = port < midiPortCount ? port : 0U;
    const auto effectiveChannel = channel < midiChannelCount ? channel : 0U;
    return captureVsc32RendererControlFrame(
        projections_[effectivePort * midiChannelCount + effectiveChannel],
        effectiveChannel, effectivePort);
  }

  [[nodiscard]] Vsc32GlobalControlFrame globalControlFrame(
      const std::size_t module = 0U,
      const Vsc32PerformanceSettings& performance = {}) const noexcept {
    return captureVsc32GlobalControlFrame(state_.global(module), performance);
  }

  // In single-module mode every source port addresses module A.  In
  // double-module mode the source port selects the corresponding module, just
  // as it does for GS common-state writes and drum-map lookup.  Keeping this
  // mapping on the cache prevents a timeline consumer from silently joining a
  // port-B event to module A's master controls.
  [[nodiscard]] std::size_t moduleForPort(const std::size_t sourcePort) const noexcept {
    if (sourcePort >= midiPortCount) return 0U;
    return state_.system().mode == GsSystemMode::singleModule ? 0U : sourcePort;
  }

  [[nodiscard]] Vsc32GlobalControlFrame globalControlFrameForPort(
      const std::size_t sourcePort,
      const Vsc32PerformanceSettings& performance = {}) const noexcept {
    return globalControlFrame(moduleForPort(sourcePort), performance);
  }

  [[nodiscard]] const GsDeviceState& state() const noexcept { return state_; }

  // The shared reducer stores the effective VSC value (00H). This accessor is
  // the separate evidence view of the received wire byte.
  [[nodiscard]] std::uint8_t rawPendingBankLsb(
      const std::size_t port, const std::size_t channel) const noexcept {
    const auto effectivePort = port < midiPortCount ? port : 0U;
    const auto effectiveChannel = channel < midiChannelCount ? channel : 0U;
    return rawPendingBankLsb_[effectivePort * midiChannelCount +
                              effectiveChannel];
  }

  [[nodiscard]] const Vsc32VoiceAllocator& voiceAllocator() const noexcept {
    return voiceAllocator_;
  }

  [[nodiscard]] const Vsc32EffectTransitionState& effectTransition(
      const std::size_t module = 0U) const noexcept {
    return effectTransitions_[module < midiPortCount ? module : 0U];
  }

  [[nodiscard]] Vsc32EffectTransitionFrame effectTransitionFrame(
      const std::size_t module = 0U) const noexcept {
    return effectTransition(module).frame();
  }

  [[nodiscard]] Vsc32DelayRingClearFrame delayRingClearFrame(
      const std::size_t module, const std::uint32_t blockFrames) const noexcept {
    return effectTransition(module).delayRingClearFrame(blockFrames);
  }

  [[nodiscard]] const Vsc32SysExProjectionResult& lastSysExProjection()
      const noexcept {
    return lastSysExProjection_;
  }

  [[nodiscard]] Vsc32SysExRendererFrame sysexRendererFrame(
      const std::size_t sourcePort,
      const Vsc32PerformanceSettings& performance = {}) const noexcept {
    const auto effectivePort = sourcePort < midiPortCount ? sourcePort : 0U;
    const auto target = makeVsc32SysExTargetFrame(
        lastSysExProjection_, effectivePort, moduleForPort(effectivePort));
    const auto targetChannel = target.kind == Vsc32SysExTargetKind::part
        ? target.partChannel
        : 0U;
    return Vsc32SysExRendererJoin::resolve(
        lastSysExProjection_, target, controlFrame(effectivePort, targetChannel),
        globalControlFrameForPort(effectivePort, performance));
  }

  void advanceEffectTransitions() noexcept {
    for (auto& transition : effectTransitions_) (void)transition.advance();
  }

private:
  void applyVoiceLifecycleEvent(const std::size_t sourcePort,
                                const RenderEvent& event) noexcept {
    if (event.type != EventType::midi1 || sourcePort >= midiPortCount ||
        event.midiSize > event.midi.size() ||
        !Vsc32Midi1MessageContract::valid(
            std::span<const std::uint8_t>{event.midi}.first(event.midiSize)))
      return;
    const auto channel = static_cast<std::uint8_t>(event.midi[0] & 0x0fU);
    const auto route = Vsc32ReceiveChannelRouter::resolve(
        state_, sourcePort, channel, event);
    if (!route.valid() || route.empty()) return;
    const auto command = static_cast<std::uint8_t>(event.midi[0] & 0xf0U);
    if (command == 0x90U && event.midi[2] != 0U) {
      for (std::size_t target = 0U; target < midiChannelCount; ++target) {
        if (!route.targets(target)) continue;
        const auto& targetProjection =
            projections_[sourcePort * midiChannelCount + target];
        const auto assignMode = targetProjection.assignMode;
        if (targetProjection.channelMode == MidiChannelMode::mono &&
            !voiceAllocator_.enforceMonoVoiceCount(
                static_cast<std::uint8_t>(sourcePort),
                static_cast<std::uint8_t>(target),
                targetProjection.channelModeValue))
          continue;
        (void)voiceAllocator_.allocate(
            ++nextNoteId_, static_cast<std::uint8_t>(sourcePort),
            static_cast<std::uint8_t>(target), event.midi[1], 0U,
            event.midi[2], assignMode);
      }
    } else if (command == 0x80U ||
               (command == 0x90U && event.midi[2] == 0U)) {
      for (std::size_t target = 0U; target < midiChannelCount; ++target) {
        if (!route.targets(target)) continue;
        const auto& projection =
            projections_[sourcePort * midiChannelCount + target];
        if (projection.holdPedal)
          voiceAllocator_.captureHold(static_cast<std::uint8_t>(sourcePort),
                                      static_cast<std::uint8_t>(target),
                                      event.midi[1]);
        else if (!projection.sostenutoPedal ||
                 !voiceAllocator_.sostenutoCaptured(
                     static_cast<std::uint8_t>(sourcePort),
                     static_cast<std::uint8_t>(target), event.midi[1]))
          voiceAllocator_.markChannelNoteReleased(
              static_cast<std::uint8_t>(sourcePort),
              static_cast<std::uint8_t>(target), event.midi[1]);
        else
          ; // Sostenuto captured this note at pedal-down; keep its tail held.
      }
    } else if (command == 0xb0U) {
      for (std::size_t target = 0U; target < midiChannelCount; ++target) {
        if (!route.targets(target)) continue;
        switch (event.midi[1]) {
          case 64U:
            if (event.midi[2] < 64U)
              voiceAllocator_.releaseHold(
                  static_cast<std::uint8_t>(sourcePort),
                  static_cast<std::uint8_t>(target));
            break;
          case 66U:
            if (event.midi[2] >= 64U)
              voiceAllocator_.captureSostenuto(
                  static_cast<std::uint8_t>(sourcePort),
                  static_cast<std::uint8_t>(target));
            else
              voiceAllocator_.releaseSostenuto(
                  static_cast<std::uint8_t>(sourcePort),
                  static_cast<std::uint8_t>(target));
            break;
          case 121U:
            voiceAllocator_.releaseSustained(
                static_cast<std::uint8_t>(sourcePort),
                static_cast<std::uint8_t>(target));
            break;
          case 120U:
            voiceAllocator_.clearChannel(
                static_cast<std::uint8_t>(sourcePort),
                static_cast<std::uint8_t>(target));
            break;
          case 123U:
            voiceAllocator_.releaseChannel(
                static_cast<std::uint8_t>(sourcePort),
                static_cast<std::uint8_t>(target));
            break;
          default:
            break;
        }
      }
    }
  }

  void syncAll() noexcept {
    for (std::size_t index = 0U; index < gsPartCount; ++index) {
      projections_[index] = captureVsc32PartProjection(state_.part(
          index / midiChannelCount, index % midiChannelCount));
      // Keep raw wire evidence separate from the effective reducer latch.
      projections_[index].pendingBankLsb = rawPendingBankLsb_[index];
    }
  }

  GsDeviceState state_{};
  std::array<std::uint8_t, gsPartCount> rawPendingBankLsb_{};
  Vsc32SoundSetSelectionState soundSet_{};
  Vsc32VoiceAllocator voiceAllocator_{};
  Vsc32PerformancePresetSelectionState performancePreset_{};
  std::array<Vsc32EffectTransitionState, midiPortCount> effectTransitions_{};
  Vsc32SysExProjectionResult lastSysExProjection_{};
  std::uint64_t nextNoteId_{};
  std::array<Vsc32PartRenderProjection, gsPartCount> projections_{};
};

// Fixed-capacity event-boundary receipt for sample-accurate handoff.  The
// reducer remains the single state authority; this log records the exact
// sample offset and post-event channel projection that a renderer must join.
// It is intentionally value-only so an adapter can keep event timing without
// retaining caller-owned MIDI/SysEx buffers or allocating on the audio path.
struct Vsc32ProjectionBoundary {
  std::uint32_t sampleOffset{};
  std::uint8_t sourcePort{};
  std::uint8_t channel{};
  Vsc32ReceiveChannelRouteFrame receiveRoute{};
  bool receiveRouteReady{};
  MidiApplyResult result{MidiApplyResult::invalid};
  Vsc32RendererControlFrame controls{};
  Vsc32GlobalControlFrame global{};
  std::uint8_t globalModule{};
  Vsc32EffectTransitionFrame effectTransition{};
  Vsc32SysExStateJoinResult sysexState{};
  bool sysexStateReady{};
  Vsc32RendererEventJoinResult rendererEvent{};
  bool rendererEventReady{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto universalProtocolDeferred =
        result == MidiApplyResult::unsupported && sysexStateReady &&
        (sysexState.renderer.projection.kind ==
             Vsc32SysExProjectionKind::universalRealtime ||
         sysexState.renderer.projection.kind ==
             Vsc32SysExProjectionKind::universalScaleTuning);
    if (!(sourcePort < midiPortCount && channel < midiChannelCount &&
           globalModule < midiPortCount &&
           result != MidiApplyResult::invalid &&
           (result != MidiApplyResult::unsupported ||
            universalProtocolDeferred) &&
           controls.valid() && controls.port == sourcePort &&
           controls.channel == channel && global.valid() &&
           effectTransition.valid()))
      return false;
    if (sysexStateReady && rendererEventReady) return false;
    if (receiveRouteReady &&
        (!receiveRoute.valid() || receiveRoute.sourcePort != sourcePort ||
         receiveRoute.sourceChannel != channel || !rendererEventReady))
      return false;
    if (sysexStateReady && !sysexState.valid()) return false;
    if (rendererEventReady)
      return rendererEvent.valid() && rendererEvent.port == sourcePort &&
             rendererEvent.channel == channel;
    return true;
  }
};

class Vsc32RealtimeProjectionTimeline final {
public:
  static constexpr std::size_t capacity =
      Vsc32EventSchedulerContract::shortQueueCapacity;

  [[nodiscard]] bool append(Vsc32RealtimeProjectionCache& cache,
                            const std::size_t sourcePort,
                            const RenderEvent& event,
                            const Vsc32PerformanceSettings& performance = {}) noexcept {
    if (count_ >= capacity || sourcePort >= midiPortCount ||
        event.sourcePort != sourcePort || !performance.valid() ||
        (count_ != 0U && event.sampleOffset < lastSampleOffset_))
      return false;
    if (event.type == EventType::midi1) {
      if (event.midiSize > event.midi.size() ||
          !Vsc32Midi1MessageContract::valid(
              std::span<const std::uint8_t>{event.midi}.first(
                  event.midiSize)))
        return false;
    } else if (event.type == EventType::sysex) {
      if (event.sysex.empty() ||
          event.sysex.size() > Vsc32EventSchedulerContract::longMessageBytes ||
          !classifyVsc32SysEx(event.sysex).valid())
        return false;
    } else {
      return false;
    }
    const auto result = cache.applyEvent(sourcePort, event);
    const auto deferredUniversalProtocol =
        event.type == EventType::sysex &&
        (classifyVsc32SysEx(event.sysex).kind ==
             Vsc32SysExProjectionKind::universalRealtime ||
         classifyVsc32SysEx(event.sysex).kind ==
             Vsc32SysExProjectionKind::universalParameterList ||
         classifyVsc32SysEx(event.sysex).kind ==
             Vsc32SysExProjectionKind::universalScaleTuning) &&
        result == MidiApplyResult::unsupported;
    if (result == MidiApplyResult::invalid ||
        (result == MidiApplyResult::unsupported && !deferredUniversalProtocol))
      return false;
    const auto channel = event.type == EventType::midi1
        ? static_cast<std::uint8_t>(event.midi[0] & 0x0fU)
        : static_cast<std::uint8_t>(0U);
    auto& boundary = boundaries_[count_];
    boundary = {};
    boundary.sampleOffset = event.sampleOffset;
    boundary.sourcePort = static_cast<std::uint8_t>(sourcePort);
    boundary.channel = channel;
    boundary.result = result;
    boundary.controls = cache.controlFrame(sourcePort, channel);
    boundary.global = cache.globalControlFrameForPort(sourcePort, performance);
    boundary.globalModule =
        static_cast<std::uint8_t>(cache.moduleForPort(sourcePort));
    boundary.effectTransition =
        cache.effectTransitionFrame(cache.moduleForPort(sourcePort));
    if (event.type == EventType::midi1) {
      boundary.receiveRoute = Vsc32ReceiveChannelRouter::resolve(
          cache.state(), sourcePort, channel, event);
      const auto command = static_cast<std::uint8_t>(event.midi[0] & 0xf0U);
      if (command == 0xc0U)
        Vsc32ProgramDelegationGuard::filter(
            Vsc32ProgramDelegationContract{}, cache.state(), sourcePort,
            command, boundary.receiveRoute);
      boundary.receiveRouteReady = true;
      boundary.rendererEvent = Vsc32RendererEventJoin::resolve(
          event, cache.projection(sourcePort, channel), boundary.global,
          sourcePort, channel);
      // A reducer-ignored event (including the GM1 quiet interval) remains a
      // valid diagnostic boundary but must not be interpreted as an audible
      // renderer command by a value-only consumer.
      if (result == MidiApplyResult::ignored)
        boundary.rendererEvent.status = Vsc32RendererEventStatus::ignored;
      boundary.rendererEventReady = true;
    } else {
      // A SysEx message arriving during the GM1 quiet interval is a valid
      // reducer-ignored boundary, but it has no post-reducer projection to
      // hand to a renderer. Keep the diagnostic boundary and suppress only
      // the typed SysEx state frame instead of turning it into a backend
      // failure.
      if (result != MidiApplyResult::ignored) {
        boundary.sysexState = Vsc32SysExStateJoin::resolve(
            cache.sysexRendererFrame(sourcePort, performance), cache.state());
        boundary.sysexStateReady = true;
      }
    }
    if (!boundary.valid()) return false;
    ++count_;
    lastSampleOffset_ = event.sampleOffset;
    return true;
  }

  // Direct bridge for the driver-ingress materializer.  Keeping the routed
  // value intact here prevents a host adapter from accidentally collapsing a
  // converted port-B event onto module A before projection.
  [[nodiscard]] bool append(
      Vsc32RealtimeProjectionCache& cache,
      const Vsc32IngressTimestampConverter::RoutedEvent& routed,
      const Vsc32PerformanceSettings& performance = {}) noexcept {
    if (!routed.valid()) return false;
    return append(cache, routed.sourcePort, routed.event, performance);
  }

  void reset() noexcept {
    count_ = 0U;
    lastSampleOffset_ = 0U;
    boundaries_.fill({});
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] const Vsc32ProjectionBoundary& boundary(
      const std::size_t index) const noexcept {
    return boundaries_[index < count_ ? index : 0U];
  }
  [[nodiscard]] const Vsc32RendererEventJoinResult& rendererEvent(
      const std::size_t index) const noexcept {
    return boundaries_[index < count_ ? index : 0U].rendererEvent;
  }
  [[nodiscard]] const Vsc32EffectTransitionFrame& effectTransition(
      const std::size_t index) const noexcept {
    return boundaries_[index < count_ ? index : 0U].effectTransition;
  }
  [[nodiscard]] const Vsc32SysExStateJoinResult& sysexState(
      const std::size_t index) const noexcept {
    return boundaries_[index < count_ ? index : 0U].sysexState;
  }

private:
  std::array<Vsc32ProjectionBoundary, capacity> boundaries_{};
  std::size_t count_{};
  std::uint32_t lastSampleOffset_{};
};

// Fixed-storage consumer for the projection boundary.  This is the native
// handoff point a renderer can read without reaching back into GsDeviceState;
// it deliberately does not claim that the delegated alpha has adopted every
// field in its private voice equations.
class Vsc32RealtimeProjectionConsumer final {
public:
  static constexpr std::size_t partCount = gsPartCount;
  static constexpr std::size_t voiceCapacity = Vsc32VoiceAllocator::capacity;
  static constexpr std::size_t eventBoundaryCapacity =
      Vsc32RealtimeProjectionTimeline::capacity;
  static constexpr std::size_t drumKeyCapacity =
      midiPortCount * midiChannelCount * gsDrumKeyCount;

  [[nodiscard]] static constexpr bool generationCanAdvance(
      const std::uint64_t generation) noexcept {
    return generation != std::numeric_limits<std::uint64_t>::max();
  }

  [[nodiscard]] bool sync(
      const Vsc32RealtimeProjectionCache& cache,
      const Vsc32PerformanceSettings& performance = {},
      const std::size_t module = 0U) noexcept {
    if (module >= midiPortCount || !generationCanAdvance(generation_))
      return false;
    // Validate the complete source snapshot before mutating destination
    // storage. This keeps a failed handoff from exposing mixed-generation
    // control, voice, drum, or status data to a realtime consumer.
    const auto sourceIsValid = [&]() noexcept {
      for (std::size_t port = 0U; port < midiPortCount; ++port) {
        if (cache.moduleForPort(port) >= midiPortCount) return false;
        for (std::size_t channel = 0U; channel < midiChannelCount; ++channel)
          if (!cache.controlFrame(port, channel).valid()) return false;
      }
      for (std::size_t moduleIndex = 0U; moduleIndex < midiPortCount;
           ++moduleIndex)
        if (!cache.globalControlFrame(moduleIndex, performance).valid())
          return false;
      for (std::size_t index = 0U; index < voiceCapacity; ++index) {
        const auto& voice = cache.voiceAllocator().voice(index);
        if (!voice.valid() || cache.moduleForPort(voice.port) >= midiPortCount)
          return false;
        const auto controlIndex =
            static_cast<std::size_t>(voice.port) * midiChannelCount +
            static_cast<std::size_t>(voice.channel);
        if (controlIndex >= partCount ||
            !captureVsc32VoiceRenderFrame(
                 voice, cache.controlFrame(voice.port, voice.channel))
                 .valid())
          return false;
      }
      for (std::size_t port = 0U; port < midiPortCount; ++port)
        for (std::size_t channel = 0U; channel < midiChannelCount; ++channel)
          if (cache.projection(port, channel).drumPart)
            for (std::size_t note = 0U; note < gsDrumKeyCount; ++note)
              if (!captureVsc32DrumKeyProjection(cache.state(), port, channel,
                                                  note)
                       .valid())
                return false;
      for (std::size_t effectModule = 0U; effectModule < midiPortCount;
           ++effectModule)
        if (!cache.effectTransitionFrame(effectModule).valid()) return false;
      const auto status = Vsc32StatusProjection::capture(
          cache.voiceAllocator());
      if (!status.valid()) return false;
      return Vsc32CpuLoadBudgetFrame::capture(performance, status).valid();
    };
    if (!sourceIsValid()) return false;
    for (std::size_t port = 0U; port < midiPortCount; ++port) {
      portModules_[port] = static_cast<std::uint8_t>(cache.moduleForPort(port));
      for (std::size_t channel = 0U; channel < midiChannelCount; ++channel) {
        const auto index = port * midiChannelCount + channel;
        const auto frame = cache.controlFrame(port, channel);
        if (!frame.valid()) return false;
        controlFrames_[index] = frame;
      }
    }
    for (std::size_t moduleIndex = 0U; moduleIndex < midiPortCount;
         ++moduleIndex) {
      const auto frame = cache.globalControlFrame(moduleIndex, performance);
      if (!frame.valid()) return false;
      globalFramesByModule_[moduleIndex] = frame;
    }
    for (std::size_t index = 0U; index < voiceCapacity; ++index) {
      const auto& voice = cache.voiceAllocator().voice(index);
      if (!voice.valid()) return false;
      voices_[index] = voice;
      voiceModules_[index] = static_cast<std::uint8_t>(
          cache.moduleForPort(static_cast<std::size_t>(voice.port)));
      const auto controlIndex =
          static_cast<std::size_t>(voice.port) * midiChannelCount +
          static_cast<std::size_t>(voice.channel);
      if (controlIndex >= controlFrames_.size()) return false;
      voiceFrames_[index] =
          captureVsc32VoiceRenderFrame(voice, controlFrames_[controlIndex]);
      if (!voiceFrames_[index].valid()) return false;
    }
    for (std::size_t port = 0U; port < midiPortCount; ++port) {
      for (std::size_t channel = 0U; channel < midiChannelCount; ++channel) {
        const auto drumPart = cache.projection(port, channel).drumPart;
        for (std::size_t note = 0U; note < gsDrumKeyCount; ++note) {
          const auto index =
              (port * midiChannelCount + channel) * gsDrumKeyCount + note;
          if (!drumPart) {
            drumKeys_[index] = {};
            continue;
          }
          const auto key = captureVsc32DrumKeyProjection(
              cache.state(), port, channel, note);
          if (!key.valid()) return false;
          drumKeys_[index] = key;
        }
      }
    }
    globalFrame_ = globalFramesByModule_[module];
    for (std::size_t effectModule = 0U; effectModule < midiPortCount;
         ++effectModule) {
      const auto frame = cache.effectTransitionFrame(effectModule);
      if (!frame.valid()) return false;
      effectTransitionFrames_[effectModule] = frame;
    }
    activeVoices_ = cache.voiceAllocator().activeCount();
    voiceSteals_ = cache.voiceAllocator().stealCount();
    status_ = Vsc32StatusProjection::capture(cache.voiceAllocator());
    if (!status_.valid()) return false;
    cpuLoadBudget_ = Vsc32CpuLoadBudgetFrame::capture(performance, status_);
    if (!cpuLoadBudget_.valid()) return false;
    ++generation_;
    return true;
  }

  // Copy the immutable event-boundary joins into fixed consumer storage.  A
  // native renderer can consume this value-only batch without retaining the
  // reducer, caller-owned MIDI buffers, or the timeline object itself.
  [[nodiscard]] bool syncTimeline(
      const Vsc32RealtimeProjectionTimeline& timeline) noexcept {
    if (timeline.size() > eventBoundaryCapacity) return false;
    // Validate the complete source before touching destination storage.  A
    // rejected batch must not expose a partially-cleared snapshot to the
    // realtime consumer.
    std::uint32_t previousOffset = 0U;
    bool first = true;
    for (std::size_t index = 0U; index < timeline.size(); ++index) {
      const auto& boundary = timeline.boundary(index);
      if (!boundary.valid()) return false;
      if (!first && boundary.sampleOffset < previousOffset) return false;
      previousOffset = boundary.sampleOffset;
      first = false;
      if (boundary.receiveRouteReady && !boundary.receiveRoute.valid())
        return false;
      if (boundary.sysexStateReady && !boundary.sysexState.valid())
        return false;
      if (boundary.rendererEventReady && !boundary.rendererEvent.valid())
        return false;
      if (boundary.rendererEventReady &&
          (!boundary.receiveRouteReady ||
           !Vsc32RendererEventDescriptor::routeMatches(
               Vsc32RendererEventDescriptor::from(
                   boundary.rendererEvent, boundary.sampleOffset,
                   boundary.receiveRoute.targetMask),
               boundary.receiveRoute)))
        return false;
    }
    rendererEventReady_.fill(false);
    rendererEvents_.fill({});
    effectTransitions_.fill({});
    sysexStateReady_.fill(false);
    sysexStates_.fill({});
    globalFrames_.fill({});
    globalModules_.fill({});
    receiveChannelRoutes_.fill({});
    receiveChannelRouteReady_.fill(false);
    for (std::size_t index = 0U; index < timeline.size(); ++index) {
      const auto& boundary = timeline.boundary(index);
      globalFrames_[index] = boundary.global;
      globalModules_[index] = boundary.globalModule;
      receiveChannelRoutes_[index] = boundary.receiveRoute;
      receiveChannelRouteReady_[index] = boundary.receiveRouteReady;
      effectTransitions_[index] = boundary.effectTransition;
      sysexStates_[index] = boundary.sysexState;
      sysexStateReady_[index] = boundary.sysexStateReady;
      if (!boundary.rendererEventReady) continue;
      rendererEvents_[index] = Vsc32RendererEventDescriptor::from(
          boundary.rendererEvent, boundary.sampleOffset,
          boundary.receiveRouteReady ? boundary.receiveRoute.targetMask : 0U);
      rendererEventReady_[index] = true;
    }
    rendererEventCount_ = timeline.size();
    return true;
  }

  [[nodiscard]] const Vsc32RendererControlFrame& controlFrame(
      const std::size_t port, const std::size_t channel) const noexcept {
    const auto index = (port < midiPortCount ? port : 0U) * midiChannelCount +
                       (channel < midiChannelCount ? channel : 0U);
    return controlFrames_[index];
  }

  [[nodiscard]] const Vsc32GlobalControlFrame& globalFrame() const noexcept {
    return globalFrame_;
  }
  [[nodiscard]] const Vsc32GlobalControlFrame& globalFrame(
      const std::size_t index) const noexcept {
    return globalFrames_[index < eventBoundaryCapacity ? index : 0U];
  }
  [[nodiscard]] const Vsc32EffectTransitionFrame& effectTransitionFrame(
      const std::size_t module = 0U) const noexcept {
    return effectTransitionFrames_[module < midiPortCount ? module : 0U];
  }
  [[nodiscard]] std::uint8_t globalModule(
      const std::size_t index) const noexcept {
    return globalModules_[index < eventBoundaryCapacity ? index : 0U];
  }
  [[nodiscard]] bool receiveChannelRouteReady(
      const std::size_t index) const noexcept {
    return index < eventBoundaryCapacity && receiveChannelRouteReady_[index];
  }
  [[nodiscard]] const Vsc32ReceiveChannelRouteFrame& receiveChannelRoute(
      const std::size_t index) const noexcept {
    return receiveChannelRoutes_[index < eventBoundaryCapacity ? index : 0U];
  }
  [[nodiscard]] bool rendererEventReady(
      const std::size_t index) const noexcept {
    return index < rendererEventCount_ && rendererEventReady_[index];
  }
  [[nodiscard]] const Vsc32RendererEventDescriptor& rendererEvent(
      const std::size_t index) const noexcept {
    return rendererEvents_[index < eventBoundaryCapacity ? index : 0U];
  }
  [[nodiscard]] const Vsc32EffectTransitionFrame& effectTransition(
      const std::size_t index) const noexcept {
    return effectTransitions_[index < eventBoundaryCapacity ? index : 0U];
  }
  [[nodiscard]] bool sysexStateReady(const std::size_t index) const noexcept {
    return index < rendererEventCount_ && sysexStateReady_[index];
  }
  [[nodiscard]] const Vsc32SysExStateJoinResult& sysexState(
      const std::size_t index) const noexcept {
    return sysexStates_[index < eventBoundaryCapacity ? index : 0U];
  }
  [[nodiscard]] Vsc32EffectRoutingFrame effectRoutingFrame(
      const std::size_t port, const std::size_t channel) const noexcept {
    const auto index = (port < midiPortCount ? port : 0U) * midiChannelCount +
                       (channel < midiChannelCount ? channel : 0U);
    const auto effectivePort = port < midiPortCount ? port : 0U;
    const auto module = portModules_[effectivePort] < midiPortCount
        ? portModules_[effectivePort]
        : 0U;
    return captureVsc32EffectRoutingFrame(controlFrames_[index],
                                          globalFramesByModule_[module]);
  }
  [[nodiscard]] std::size_t activeVoiceCount() const noexcept {
    return activeVoices_;
  }
  [[nodiscard]] std::uint64_t voiceStealCount() const noexcept {
    return voiceSteals_;
  }
  [[nodiscard]] const Vsc32StatusProjection& status() const noexcept {
    return status_;
  }
  [[nodiscard]] const Vsc32CpuLoadBudgetFrame& cpuLoadBudget() const noexcept {
    return cpuLoadBudget_;
  }
  [[nodiscard]] const Vsc32VoiceStateContract& voice(
      const std::size_t index) const noexcept {
    return voices_[index < voiceCapacity ? index : 0U];
  }
  [[nodiscard]] const Vsc32VoiceRenderFrame& voiceFrame(
      const std::size_t index) const noexcept {
    return voiceFrames_[index < voiceCapacity ? index : 0U];
  }
  [[nodiscard]] Vsc32VoiceRenderRequest voiceRenderRequest(
      const std::size_t index) const noexcept {
    const auto voiceIndex = index < voiceCapacity ? index : 0U;
    return Vsc32VoiceRenderJoin::resolve(
        voiceFrame(voiceIndex),
        globalFramesByModule_[voiceModules_[voiceIndex] < midiPortCount
                                  ? voiceModules_[voiceIndex]
                                  : 0U]);
  }
  [[nodiscard]] const Vsc32DrumKeyProjection& drumKey(
      const std::size_t port, const std::size_t channel,
      const std::size_t note) const noexcept {
    const auto effectivePort = port < midiPortCount ? port : 0U;
    const auto effectiveChannel = channel < midiChannelCount ? channel : 0U;
    const auto effectiveNote = note < gsDrumKeyCount ? note : 0U;
    return drumKeys_[(effectivePort * midiChannelCount + effectiveChannel) *
                     gsDrumKeyCount + effectiveNote];
  }
  [[nodiscard]] Vsc32DrumVoiceResolutionResult drumVoiceRequest(
      const std::size_t port, const std::size_t channel,
      const std::size_t note, const std::uint8_t velocity) const noexcept {
    return Vsc32DrumVoiceResolver::resolve(drumKey(port, channel, note),
                                           velocity);
  }
  [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }

  void reset() noexcept {
    controlFrames_.fill({});
    globalFrame_ = {};
    globalFramesByModule_.fill({});
    voiceModules_.fill(0U);
    portModules_.fill(0U);
    effectTransitionFrames_.fill({});
    globalFrames_.fill({});
    globalModules_.fill({});
    receiveChannelRoutes_.fill({});
    receiveChannelRouteReady_.fill(false);
    voices_.fill({});
    voiceFrames_.fill({});
    drumKeys_.fill({});
    activeVoices_ = 0U;
    voiceSteals_ = 0U;
    status_ = {};
    cpuLoadBudget_ = {};
    rendererEvents_.fill({});
    effectTransitions_.fill({});
    sysexStateReady_.fill(false);
    sysexStates_.fill({});
    rendererEventReady_.fill(false);
    rendererEventCount_ = 0U;
    generation_ = 0U;
  }

private:
  std::array<Vsc32RendererControlFrame, partCount> controlFrames_{};
  Vsc32GlobalControlFrame globalFrame_{};
  std::array<Vsc32GlobalControlFrame, midiPortCount> globalFramesByModule_{};
  std::array<std::uint8_t, voiceCapacity> voiceModules_{};
  std::array<std::uint8_t, midiPortCount> portModules_{};
  std::array<Vsc32GlobalControlFrame, eventBoundaryCapacity> globalFrames_{};
  std::array<std::uint8_t, eventBoundaryCapacity> globalModules_{};
  std::array<Vsc32ReceiveChannelRouteFrame, eventBoundaryCapacity>
      receiveChannelRoutes_{};
  std::array<bool, eventBoundaryCapacity> receiveChannelRouteReady_{};
  std::array<Vsc32EffectTransitionFrame, midiPortCount>
      effectTransitionFrames_{};
  std::array<Vsc32VoiceStateContract, voiceCapacity> voices_{};
  std::array<Vsc32VoiceRenderFrame, voiceCapacity> voiceFrames_{};
  std::array<Vsc32DrumKeyProjection, drumKeyCapacity> drumKeys_{};
  std::array<Vsc32RendererEventDescriptor, eventBoundaryCapacity>
      rendererEvents_{};
  std::array<Vsc32EffectTransitionFrame, eventBoundaryCapacity>
      effectTransitions_{};
  std::array<Vsc32SysExStateJoinResult, eventBoundaryCapacity> sysexStates_{};
  std::array<bool, eventBoundaryCapacity> sysexStateReady_{};
  std::array<bool, eventBoundaryCapacity> rendererEventReady_{};
  std::size_t rendererEventCount_{};
  std::size_t activeVoices_{};
  std::uint64_t voiceSteals_{};
  Vsc32StatusProjection status_{};
  Vsc32CpuLoadBudgetFrame cpuLoadBudget_{};
  std::uint64_t generation_{};
};

// Allocation-free consumer for the global control timeline.  The delegated
// dry renderer produces one module-local stereo span; this boundary applies
// the immutable block-entry frame and each timed module frame at the exact
// sample offset.  Keeping the operation in ADEL makes SysEx-derived global
// state (master volume/pan and performance gain) an executable consumer fact,
// rather than a helper hidden inside the backend adapter.
struct Vsc32GlobalTimelineMixContract {
  bool blockEntryFrameApplied{true};
  bool timedFramesApplied{true};
  bool moduleIdentityApplied{true};
  bool sampleAccurateBoundaries{true};
  bool transactionalApply{true};
  bool allocationFree{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return blockEntryFrameApplied && timedFramesApplied &&
           moduleIdentityApplied && sampleAccurateBoundaries &&
           transactionalApply && allocationFree;
  }
};

class Vsc32GlobalTimelineMixConsumer final {
 public:
  [[nodiscard]] static bool apply(
      const std::span<float> left, const std::span<float> right,
      const std::size_t module, const std::uint32_t segmentStart,
      const std::uint32_t segmentEnd,
      const Vsc32GlobalControlFrame& blockEntry,
      const Vsc32RealtimeProjectionTimeline& timeline) noexcept {
    if (module >= midiPortCount || segmentEnd < segmentStart ||
        left.size() != right.size() ||
        left.size() != static_cast<std::size_t>(segmentEnd - segmentStart) ||
        !blockEntry.valid())
      return false;
    // Preflight the complete audio span before applying any timed segment.
    // RendererMixJoin also guards each subspan, but this outer pass prevents
    // a malformed later segment from leaving an earlier segment mixed.
    for (std::size_t index = 0U; index < left.size(); ++index)
      if (!std::isfinite(left[index]) || !std::isfinite(right[index]))
        return false;
    // Validate every boundary before touching either output span. This keeps
    // a malformed late boundary from leaving a partially mixed segment.
    std::uint32_t previousOffset = 0U;
    bool firstBoundary = true;
    for (std::size_t index = 0U; index < timeline.size(); ++index) {
      const auto& boundary = timeline.boundary(index);
      if (!boundary.valid() ||
          (!firstBoundary && boundary.sampleOffset < previousOffset))
        return false;
      previousOffset = boundary.sampleOffset;
      firstBoundary = false;
    }
    auto current = blockEntry;
    std::size_t cursor = 0U;
    for (std::size_t index = 0U; index < timeline.size(); ++index) {
      const auto& boundary = timeline.boundary(index);
      if (boundary.sampleOffset < segmentStart) {
        if (boundary.globalModule == module) current = boundary.global;
        continue;
      }
      if (boundary.sampleOffset > segmentEnd) break;
      const auto end = static_cast<std::size_t>(
          boundary.sampleOffset - segmentStart);
      if (end < cursor || end > left.size()) return false;
      if (end != cursor &&
          !Vsc32RendererMixJoin::apply(left.subspan(cursor, end - cursor),
                                       right.subspan(cursor, end - cursor),
                                       current))
        return false;
      if (boundary.globalModule == module) current = boundary.global;
      cursor = end;
    }
    return Vsc32RendererMixJoin::apply(left.subspan(cursor),
                                       right.subspan(cursor), current);
  }
};

// The ADEL adapter has two distinct identities at this boundary: a source
// port owns the delegated voice state, while the GS module selected by that
// port owns global controls/mix.  Keeping the pair typed prevents the
// single-module mapping from accidentally collapsing the two delegates.
struct Vsc32DelegatedPortRoutingContract {
  bool sourcePortValidated{true};
  bool delegatePortEqualsSourcePort{true};
  bool globalModuleIdentityPreserved{true};
  bool singleModuleGlobalSharing{true};
  bool doubleModuleGlobalSeparation{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return sourcePortValidated && delegatePortEqualsSourcePort &&
           globalModuleIdentityPreserved && singleModuleGlobalSharing &&
           doubleModuleGlobalSeparation;
  }
};

struct Vsc32DelegatedPortRoute {
  std::uint8_t sourcePort{};
  std::uint8_t delegatePort{};
  std::uint8_t globalModule{};
  bool bound{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return bound && sourcePort < midiPortCount &&
           delegatePort < midiPortCount && globalModule < midiPortCount &&
           delegatePort == sourcePort;
  }

  [[nodiscard]] static constexpr Vsc32DelegatedPortRoute bind(
      const std::size_t source, const std::size_t module) noexcept {
    if (source >= midiPortCount || module >= midiPortCount) return {};
    return {static_cast<std::uint8_t>(source),
            static_cast<std::uint8_t>(source),
            static_cast<std::uint8_t>(module), true};
  }
};

// Projection boundary between the VSC32 state/contract producer and the
// realtime renderer.  The legacy allocator exposes 128 records while the
// current native renderer has 64 preallocated slots; keeping both numbers
// explicit prevents an accidental 128-voice parity claim.
struct Vsc32RendererHandoffContract {
  static constexpr std::uint16_t ownerVoiceRecords = 128;
  static constexpr std::uint16_t nativeRealtimeVoiceSlots = 64;

  bool midi1EventIngress{true};
  bool sampleAccuratePartControlProjection{true};
  bool dynamicPitchRefreshOnEvent{true};
  bool preallocatedVoiceStorage{true};
  bool preallocatedEffectStorage{true};
  bool stateSnapshotReadOnlyProjection{true};
  bool typedPartProjection{true};
  bool receiveChannelProjection{true};
  bool receiveChannelRoutingProjection{true};
  bool keyboardRangeProjection{true};
  bool toneModifyProjection{true};
  bool toneModifyJoinProjection{true};
  bool rpnTuningJoinProjection{true};
  bool parameterSelectorProjection{true};
  bool effectSwitchJoinProjection{true};
  bool globalTuningProjection{true};
  bool globalEffectParameterProjection{true};
  bool effectTransitionFrameProjection{true};
  bool sysexStateJoinProjection{true};
  bool sysexPartProjectionConsumer{true};
  bool sysexDrumProjectionConsumer{true};
  bool sysexProjectionConsumersTransactional{true};
  bool sysexProjectionSampleOffsets{true};
  bool envelopeTopologyProjection{true};
  bool tvfRecurrenceProjection{true};
  bool tvfFilterStepProjection{true};
  bool tvaLookupProjection{true};
  bool pitchLevelProducerProjection{true};
  bool envelopeTimeTransformProjection{true};
  bool delayControlWriterProjection{true};
  bool chorusControlWriterProjection{true};
  bool reverbControlWriterProjection{true};
  bool reverbProcessorSelectionProjection{true};
  bool reverbDirtyLatchProjection{true};
  bool delayRingGeometryProjection{true};
  bool delayRingCursorProjection{true};
  bool delayRingClearProjection{true};
  bool effectDispatcherProjection{true};
  bool effectTimingStepProjection{true};
  bool effectRampStepProjection{true};
  bool effectControlTargetProjection{true};
  bool lfoRuntimeProjection{true};
  bool modulationRenderProjection{true};
  bool toneModifyRenderProjection{true};
  bool portamentoRenderProjection{true};
  bool gainRampProjection{true};
  bool sampleCursorProjection{true};
  bool sampleReadProjection{true};
  bool directProjectionConsumerImplemented{true};
  bool voiceStateProjection{true};
  bool voiceEnvelopeCursorProjection{true};
  bool drumKeyProjection{true};
  bool drumRendererJoinProjection{true};
  bool drumVoiceValueProjection{true};
  bool sysexValueProjection{true};
  bool sysexAudioJoinProjection{true};
  bool sysexVoiceJoinProjection{true};
  bool sysexVoiceValueConsumerProjection{true};
  bool sampleDescriptorProjection{true};
  bool sostenutoCaptureProjection{true};
  bool holdCaptureProjection{true};
  bool resetPropagation{true};
  bool rendererControlFrameProjection{true};
  bool globalControlFrameProjection{true};
  bool projectionTimeline{true};
  bool globalControlTimeline{true};
  bool globalTimelineMixConsumerProjection{true};
  bool globalTimelineMixTransactional{true};
  bool timedGlobalFrameProjection{true};
  bool timedModuleIdentityProjection{true};
  bool timedReceiveChannelRoutingProjection{true};
  bool rendererEventTargetRouteMaskProjection{true};
  bool timedSysexStateJoinProjection{true};
  bool fullRendererEventSnapshotProjection{true};
  bool effectTransitionConsumerProjection{true};
  bool responseWindowProjection{true};
  bool cpuLoadBudgetProjection{true};
  bool eqSwitchProjection{true};
  bool assignModeProjection{true};
  bool rendererEventTimelineProjection{true};
  bool globalModuleRoutingProjection{true};
  bool timelineCapacityGuard{true};
  bool timelineHeapProbe{true};
  bool timelineSyncTransactional{true};
  bool projectionSyncTransactional{true};
  bool receiveMaskProjection{true};
  bool realtimeProjectionCache{true};
  bool voiceAllocatorLifecycle{true};
  bool voiceControlFrameProjection{true};
  bool channelModeJoinProjection{true};
  bool channelModeValueProjection{true};
  bool monoVoiceCountEnforcementProjection{true};
  bool panicGenerationProjection{true};
  bool pedalJoinProjection{true};
  bool rendererEventJoinProjection{true};
  bool rendererEventConsumerProjection{true};
  bool rendererEventDispatchProjection{true};
  bool rendererEventSampleOffsets{true};
  bool rendererEventOrderGuard{true};
  bool statusProjection{true};
  bool voiceRenderJoinProjection{true};
  bool voicePitchValueProjection{true};
  bool voicePitchValueConsumerProjection{true};
  bool voiceModulationValueProjection{true};
  bool voiceModulationValueConsumerProjection{true};
  bool voiceToneModifyValueProjection{true};
  bool voiceToneModifyValueConsumerProjection{true};
  bool voicePedalValueProjection{true};
  bool voicePedalValueConsumerProjection{true};
  bool voiceEffectValueProjection{true};
  bool voiceEffectValueConsumerProjection{true};
  bool voiceSelectorValueProjection{true};
  bool voiceSelectorValueConsumerProjection{true};
  bool voiceCursorValueProjection{true};
  bool voiceCursorValueConsumerProjection{true};
  bool voicePortamentoValueProjection{true};
  bool voicePortamentoValueConsumerProjection{true};
  bool voicePartValueProjection{true};
  bool voicePartValueConsumerProjection{true};
  bool voiceValueConsumersRuntimeSynchronized{true};
  bool voiceValueConsumerProjection{true};
  bool pitchJoinConsumerProjection{true};
  bool pitchTableJoinConsumerProjection{true};
  bool voiceAudioJoinProjection{true};
  bool voiceSampleAudioJoinProjection{true};
  bool voiceAudioJoinConsumerProjection{true};
  bool voiceSampleAudioJoinConsumerProjection{true};
  bool drumAudioJoinProjection{true};
  bool drumAudioJoinConsumerProjection{true};
  bool drumVoiceValueConsumerProjection{true};
  bool sysexValueConsumerProjection{true};
  bool sysexAudioDispatchConsumerProjection{true};
  bool sourcePortProjection{true};
  bool rendererEventSourcePortBinding{true};
  bool voiceGlobalModuleRouting{true};
  bool delegatedModuleAudioRouting{true};
  bool delegatedSourcePortRouting{true};
  bool delegatedReceiveChannelRouting{true};
  bool delegatedProgramRejectionProjection{true};
  bool delegatedDrumNoteExclusion{true};
  bool blockEntryGlobalSnapshot{true};
  bool routedIngressTimeline{true};
  bool projectionCacheEventShapePreflight{true};
  bool pedalSourcePortIsolation{true};
  bool velocityProjection{true};
  bool effectTransitionAdvance{true};
  bool projectionGenerationOverflowRejected{true};
  bool renderOutputCommitTransactional{true};
  Vsc32RendererParityStatus parityStatus{Vsc32RendererParityStatus::partial};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return ownerVoiceRecords == 128 && nativeRealtimeVoiceSlots > 0 &&
           nativeRealtimeVoiceSlots <= ownerVoiceRecords && midi1EventIngress &&
           sampleAccuratePartControlProjection && dynamicPitchRefreshOnEvent &&
           preallocatedVoiceStorage && preallocatedEffectStorage &&
           stateSnapshotReadOnlyProjection && typedPartProjection &&
           receiveChannelProjection && receiveChannelRoutingProjection &&
           keyboardRangeProjection &&
           toneModifyProjection && toneModifyJoinProjection &&
           rpnTuningJoinProjection &&
           parameterSelectorProjection &&
           effectSwitchJoinProjection &&
           globalTuningProjection &&
           globalEffectParameterProjection &&
            effectTransitionFrameProjection &&
           sysexStateJoinProjection && sysexPartProjectionConsumer &&
           sysexDrumProjectionConsumer && sysexProjectionConsumersTransactional &&
           sysexProjectionSampleOffsets &&
           envelopeTopologyProjection && tvfRecurrenceProjection &&
           tvfFilterStepProjection &&
           tvaLookupProjection &&
           pitchLevelProducerProjection &&
           envelopeTimeTransformProjection &&
           delayControlWriterProjection &&
           chorusControlWriterProjection &&
           reverbControlWriterProjection &&
           reverbProcessorSelectionProjection &&
           reverbDirtyLatchProjection &&
           delayRingGeometryProjection &&
           delayRingCursorProjection &&
           delayRingClearProjection &&
           effectDispatcherProjection &&
           effectTimingStepProjection &&
           effectRampStepProjection &&
           effectControlTargetProjection &&
           lfoRuntimeProjection && modulationRenderProjection &&
           toneModifyRenderProjection &&
           portamentoRenderProjection &&
           gainRampProjection &&
           sampleCursorProjection && directProjectionConsumerImplemented &&
           sampleReadProjection &&
           voiceStateProjection && voiceEnvelopeCursorProjection &&
           drumKeyProjection && drumRendererJoinProjection &&
           drumVoiceValueProjection &&
           sysexValueProjection &&
           sysexAudioJoinProjection &&
           sysexVoiceJoinProjection &&
           sysexVoiceValueConsumerProjection &&
           sampleDescriptorProjection &&
           sostenutoCaptureProjection &&
           holdCaptureProjection &&
           resetPropagation &&
            rendererControlFrameProjection &&
            globalControlFrameProjection && projectionTimeline &&
            globalTimelineMixConsumerProjection && globalTimelineMixTransactional &&
            timedGlobalFrameProjection && timedModuleIdentityProjection &&
            timedReceiveChannelRoutingProjection &&
            rendererEventTargetRouteMaskProjection &&
            timedSysexStateJoinProjection && fullRendererEventSnapshotProjection &&
            effectTransitionConsumerProjection && responseWindowProjection &&
            cpuLoadBudgetProjection && eqSwitchProjection &&
            assignModeProjection &&
            rendererEventTimelineProjection &&
            globalModuleRoutingProjection &&
            globalControlTimeline && timelineCapacityGuard && timelineHeapProbe &&
            timelineSyncTransactional && projectionSyncTransactional &&
           receiveMaskProjection &&
           realtimeProjectionCache && voiceAllocatorLifecycle &&
            voiceControlFrameProjection && channelModeJoinProjection &&
            channelModeValueProjection &&
            monoVoiceCountEnforcementProjection &&
            panicGenerationProjection &&
            pedalJoinProjection &&
             rendererEventJoinProjection &&
             rendererEventConsumerProjection &&
             rendererEventDispatchProjection &&
             rendererEventSampleOffsets &&
            rendererEventOrderGuard &&
            statusProjection &&
            voiceRenderJoinProjection &&
            voicePitchValueProjection &&
            voicePitchValueConsumerProjection &&
            voiceModulationValueProjection &&
            voiceModulationValueConsumerProjection &&
            voiceToneModifyValueProjection &&
            voiceToneModifyValueConsumerProjection &&
            voicePedalValueProjection &&
            voicePedalValueConsumerProjection &&
            voiceEffectValueProjection &&
            voiceEffectValueConsumerProjection &&
            voiceSelectorValueProjection &&
            voiceSelectorValueConsumerProjection &&
            voiceCursorValueProjection &&
            voiceCursorValueConsumerProjection &&
            voicePortamentoValueProjection &&
            voicePortamentoValueConsumerProjection &&
            voicePartValueProjection &&
            voicePartValueConsumerProjection &&
            voiceValueConsumersRuntimeSynchronized &&
             voiceValueConsumerProjection &&
             pitchJoinConsumerProjection && pitchTableJoinConsumerProjection &&
             voiceAudioJoinProjection &&
            voiceSampleAudioJoinProjection &&
            voiceAudioJoinConsumerProjection &&
            voiceSampleAudioJoinConsumerProjection &&
             drumAudioJoinProjection &&
             drumAudioJoinConsumerProjection &&
             drumVoiceValueConsumerProjection && sysexValueConsumerProjection &&
             sysexAudioDispatchConsumerProjection &&
           sourcePortProjection && rendererEventSourcePortBinding &&
           voiceGlobalModuleRouting && delegatedModuleAudioRouting &&
            delegatedSourcePortRouting &&
            delegatedReceiveChannelRouting && delegatedProgramRejectionProjection &&
            delegatedDrumNoteExclusion &&
           blockEntryGlobalSnapshot &&
           routedIngressTimeline &&
           projectionCacheEventShapePreflight &&
           pedalSourcePortIsolation &&
            velocityProjection && effectTransitionAdvance &&
            projectionGenerationOverflowRejected &&
            renderOutputCommitTransactional;
  }
};

// Keep the recovered owner allocator geometry and the native handoff capacity
// tied together at compile time; a changed constant must update both evidence
// domains instead of silently changing the advertised voice topology.
static_assert(Vsc32RendererHandoffContract::ownerVoiceRecords ==
              Vsc32VoiceTopologyContract::allocatorRecordCount);
static_assert(Vsc32RendererHandoffContract::nativeRealtimeVoiceSlots ==
              Vsc32VoiceAllocator::capacity);

struct Vsc32FeatureContractSet {
  static constexpr std::uint16_t schemaVersion = 1;

  std::uint16_t contractSchemaVersion{schemaVersion};
  Vsc32PerformanceSettings performance{};
  Vsc32ProgramSelection selection{};
  Vsc32ZoneResolutionContract zoneResolution{};
  Vsc32SampleResolutionContract sampleResolution{};
  Vsc32ProgramResolutionContract programResolution{};
  Vsc32ProgramDelegationContract programDelegation{};
  Vsc32BankSelectionProjectionContract bankSelectionProjection{};
  Vsc32EffectRoutingContract effects{};
  Vsc32EnvelopeContract envelope{};
  Vsc32EnvelopeCurveJoinContract envelopeCurveJoin{};
  Vsc32EnvelopeCurveStateJoinContract envelopeCurveStateJoin{};
  Vsc32TvfRecurrenceContract tvfRecurrence{};
  Vsc32TvfFilterStepContract tvfFilterStep{};
  Vsc32TvaLookupContract tvaLookup{};
  Vsc32PortamentoDurationLookupContract portamentoDurationLookup{};
  Vsc32PitchLevelProducerContract pitchLevelProducer{};
  Vsc32EnvelopeTimeTransformContract envelopeTimeTransform{};
  Vsc32DelayControlWriterContract delayControlWriter{};
  Vsc32ChorusControlWriterContract chorusControlWriter{};
  Vsc32ReverbControlWriterContract reverbControlWriter{};
  Vsc32ReverbProcessorSelectionContract reverbProcessorSelection{};
  Vsc32ReverbDirtyLatchContract reverbDirtyLatch{};
  Vsc32DelayRingGeometryContract delayRingGeometry{};
  Vsc32DelayRingCursorContract delayRingCursor{};
  Vsc32DelayRingClearContract delayRingClear{};
  Vsc32EffectDispatcherContract effectDispatcher{};
  Vsc32EffectTimingStepContract effectTimingStep{};
  Vsc32EffectRampStepContract effectRampStep{};
  Vsc32EffectControlTargetContract effectControlTarget{};
  Vsc32LfoContract lfo{};
  Vsc32ModulationRenderJoinContract modulationRenderJoin{};
  Vsc32ToneModifyRenderJoinContract toneModifyRenderJoin{};
  Vsc32PortamentoRenderJoinContract portamentoRenderJoin{};
  Vsc32GainRampContract gainRamp{};
  Vsc32SampleCursorContract sampleCursor{};
  Vsc32SampleReadContract sampleRead{};
  Vsc32InterpolationJoinContract interpolationJoin{};
  Vsc32VoiceCapacityContract capacity{};
  Vsc32AssignModeContract assignMode{};
  Vsc32EventSchedulerContract scheduler{};
  Vsc32StatusContract status{};
  Vsc32CpuLoadBudgetContract cpuLoadBudget{};
  Vsc32DriverLifecycleContract driver{};
  Vsc32AudioSinkContract sink{};
  Vsc32TransportContract transport{};
  Vsc32TransportTempoMapContract tempoMap{};
  Vsc32ADELApiContract adel{};
  Vsc32ApiSurfaceContract apiSurface{};
  Vsc32EventIngressContract eventIngress{};
  Vsc32SoundSetCoverageContract soundSets{};
  Vsc32SoundSetCountSemanticsContract soundSetCountSemantics{};
  Vsc32SettingsSurfaceContract settingsSurface{};
  Vsc32PerformancePresetContract performancePresets{};
  Vsc32DrumPlaybackContract drumPlayback{};
  Vsc32DrumVoiceJoinContract drumVoiceJoin{};
  Vsc32DrumRendererJoinContract drumRendererJoin{};
  Vsc32DrumVoiceValueContract drumVoiceValue{};
  Vsc32SysExValueContract sysexValue{};
  Vsc32ConfigSnapshotContract configSnapshot{};
  Vsc32PitchLawContract pitchLaw{};
  Vsc32PitchJoinContract pitchJoin{};
  Vsc32PitchTableJoinContract pitchTableJoin{};
  Vsc32NrpnContract nrpn{};
  Vsc32EffectLawContract effectLaw{};
  Vsc32EffectBusJoinContract effectBusJoin{};
  Vsc32EffectOutputJoinContract effectOutputJoin{};
  Vsc32EffectOutputConsumerContract effectOutputConsumer{};
  Vsc32GlobalTuningContract globalTuning{};
  Vsc32GlobalEffectParameterJoinContract globalEffectParameterJoin{};
  Vsc32EffectSwitchJoinContract effectSwitchJoin{};
  Vsc32EffectTransitionContract effectTransition{};
  Vsc32VoiceTopologyContract voiceTopology{};
  Vsc32StatePublicationContract statePublication{};
  Vsc32DeviceProtocolContract deviceProtocol{};
  Vsc32PcmPlaybackContract pcmPlayback{};
  Vsc32OutputQuantizationContract outputQuantization{};
  Vsc32StatePersistenceContract statePersistence{};
  Vsc32ApplicationBoundaryContract applicationBoundary{};
  Vsc32RuntimeDependencyContract runtimeDependency{};
  Vsc32PreparedModelContract preparedModel{};
  Vsc32WaveSetGeometryContract waveSetGeometry{};
  Vsc32PackagingBoundaryContract packagingBoundary{};
  Vsc32DriverIngressContract driverIngress{};
  Vsc32SysExProjectionContract sysexProjection{};
  Vsc32UniversalParameterListContract universalParameterList{};
  Vsc32UniversalScaleTuningStateContract universalScaleTuningState{};
  Vsc32PartNoOpBoundaryContract partNoOpBoundary{};
  Vsc32PartFlagBlockContract partFlagBlock{};
  Vsc32VoiceReserveContract voiceReserve{};
  Vsc32SysExStateJoinContract sysexStateJoin{};
  Vsc32OfflineTimingContract offlineTiming{};
  Vsc32OfflineRenderContract offlineRender{};
  Vsc32VerificationOracleContract verificationOracle{};
  Vsc32ModulationInputContract modulationInput{};
  Vsc32ModulationJoinContract modulationJoin{};
  Vsc32RpnTuningJoinContract rpnTuningJoin{};
  Vsc32ParameterSelectorJoinContract parameterSelectorJoin{};
  Vsc32ToneModifyJoinContract toneModifyJoin{};
  Vsc32PortamentoJoinContract portamentoJoin{};
  Vsc32RendererControlJoinContract rendererControlJoins{};
  Vsc32ChannelModeJoinContract channelModeJoin{};
  Vsc32ReceiveChannelRouteContract receiveChannelRoute{};
  Vsc32PedalJoinContract pedalJoin{};
  Vsc32RendererEventJoinContract rendererEventJoin{};
  Vsc32RendererEventConsumerContract rendererEventConsumer{};
  Vsc32VoicePitchValueContract voicePitchValue{};
  Vsc32VoiceModulationValueContract voiceModulationValue{};
  Vsc32VoiceToneModifyValueContract voiceToneModifyValue{};
  Vsc32VoicePedalValueContract voicePedalValue{};
  Vsc32VoiceEffectValueContract voiceEffectValue{};
  Vsc32VoiceSelectorValueContract voiceSelectorValue{};
  Vsc32VoiceCursorValueContract voiceCursorValue{};
  Vsc32VoicePortamentoValueContract voicePortamentoValue{};
  Vsc32VoicePartValueContract voicePartValue{};
  Vsc32VoiceRenderValueContract voiceRenderValue{};
  Vsc32VoiceAudioJoinContract voiceAudioJoin{};
  Vsc32VoiceSampleAudioJoinContract voiceSampleAudioJoin{};
  Vsc32DrumAudioJoinContract drumAudioJoin{};
  Vsc32SysExRendererFrameContract sysexRendererFrame{};
  Vsc32SysExAudioJoinContract sysexAudioJoin{};
  Vsc32RendererMixJoinContract rendererMixJoin{};
  Vsc32ParityGapContract parityGaps{};
  Vsc32ResetSemanticsContract resetSemantics{};
  Vsc32ResetGuardClockContract resetGuardClock{};
  Vsc32DelegatedEventRoutingContract delegatedEventRouting{};
  Vsc32DelegatedPortRoutingContract delegatedPortRouting{};
  Vsc32RendererHandoffContract rendererHandoff{};
  // These stateless contracts are intentionally checked through compact gates:
  // they are large enough that
  // embedding them here would inflate stack-sensitive snapshots. Keep their
  // aggregate promotion claims as compact value gates while still validating
  // the canonical contract definitions below.
  bool globalTimelineMixBoundaryGated{true};
  bool rendererEventDispatchBoundaryGated{true};
  bool voiceRenderJoinBoundaryGated{true};
  bool defaultVoiceStateContractGated{true};
  bool documentedNrpnTableGated{true};
  bool sysexVoiceJoinBoundaryGated{true};
  // Keep the manual-derived MIDI coverage ledger on the same promotion gate
  // as the typed contracts so a stale coverage claim cannot validate alone.
  Vsc32ManualMidiCoverage manualMidiCoverage{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (!defaultVoiceStateContractGated || !documentedNrpnTableGated ||
        !Vsc32VoiceStateContract{}.valid())
      return false;
    for (const auto& parameter : vsc32DocumentedNrpnParameters)
      if (!parameter.valid()) return false;
    return contractSchemaVersion == schemaVersion && performance.valid() && selection.valid() &&
           zoneResolution.valid() && sampleResolution.valid() &&
             programResolution.valid() && programDelegation.valid() &&
             bankSelectionProjection.valid() &&
            effects.valid() &&
           envelope.valid() && envelopeCurveJoin.valid() &&
           envelopeCurveStateJoin.valid() &&
           tvfRecurrence.valid() &&
           tvfFilterStep.valid() &&
           tvaLookup.valid() &&
           portamentoDurationLookup.valid() &&
           pitchLevelProducer.valid() &&
           envelopeTimeTransform.valid() &&
           delayControlWriter.valid() &&
           chorusControlWriter.valid() &&
           reverbControlWriter.valid() &&
           reverbProcessorSelection.valid() &&
           reverbDirtyLatch.valid() &&
           delayRingGeometry.valid() &&
           delayRingCursor.valid() &&
           delayRingClear.valid() &&
           effectDispatcher.valid() &&
           effectTimingStep.valid() &&
           effectRampStep.valid() &&
           effectControlTarget.valid() &&
           lfo.valid() &&
           modulationRenderJoin.valid() &&
           toneModifyRenderJoin.valid() &&
           portamentoRenderJoin.valid() &&
           gainRamp.valid() &&
           sampleCursor.valid() &&
           sampleRead.valid() &&
            interpolationJoin.valid() &&
            capacity.valid() && assignMode.valid() && scheduler.valid() && status.valid() &&
           cpuLoadBudget.valid() &&
           driver.valid() && sink.valid() && transport.valid() &&
           tempoMap.valid() && adel.valid() &&
           apiSurface.valid() && eventIngress.valid() && soundSets.valid() &&
           soundSetCountSemantics.valid(soundSets) &&
           drumPlayback.valid() &&
           drumVoiceJoin.valid() && drumRendererJoin.valid() &&
           drumVoiceValue.valid() &&
           sysexValue.valid() &&
           settingsSurface.valid() &&
           performancePresets.valid() &&
           configSnapshot.valid() &&
           pitchLaw.valid() &&
           pitchJoin.valid() &&
           pitchTableJoin.valid() &&
           nrpn.valid() &&
            effectLaw.valid() && effectBusJoin.valid() &&
            effectOutputJoin.valid() &&
            effectOutputConsumer.valid() &&
            globalTuning.valid() &&
            globalEffectParameterJoin.valid() &&
            effectSwitchJoin.valid() &&
            effectTransition.valid() && voiceTopology.valid() &&
           statePublication.valid() && deviceProtocol.valid() &&
           pcmPlayback.valid() && outputQuantization.valid() &&
           statePersistence.valid() && applicationBoundary.valid() &&
           runtimeDependency.valid() &&
           preparedModel.valid() &&
           waveSetGeometry.valid() &&
           packagingBoundary.valid() &&
           driverIngress.valid() && offlineRender.valid() &&
           offlineTiming.valid() &&
            sysexProjection.valid() && universalParameterList.valid() &&
            universalScaleTuningState.valid() &&
            partNoOpBoundary.valid() && partFlagBlock.valid() &&
            voiceReserve.valid() && sysexStateJoin.valid() &&
            verificationOracle.valid() &&
            modulationInput.valid() && modulationJoin.valid() &&
            rpnTuningJoin.valid() &&
            parameterSelectorJoin.valid() &&
            toneModifyJoin.valid() &&
            portamentoJoin.valid() &&
            rendererControlJoins.valid() &&
            channelModeJoin.valid() &&
            receiveChannelRoute.valid() &&
            pedalJoin.valid() &&
            rendererEventJoin.valid() &&
            rendererEventConsumer.valid() &&
            voicePitchValue.valid() &&
            voiceModulationValue.valid() &&
            voiceToneModifyValue.valid() &&
            voicePedalValue.valid() &&
            voiceEffectValue.valid() &&
            voiceSelectorValue.valid() &&
            voiceCursorValue.valid() &&
            voicePortamentoValue.valid() &&
           voicePartValue.valid() &&
           voiceRenderValue.valid() &&
            voiceAudioJoin.valid() &&
            voiceSampleAudioJoin.valid() &&
            drumAudioJoin.valid() &&
            sysexRendererFrame.valid() &&
            sysexAudioJoin.valid() &&
             rendererMixJoin.valid() &&
             Vsc32GlobalTimelineMixContract{}.valid() &&
             Vsc32RendererEventDispatchContract{}.valid() &&
             Vsc32VoiceRenderJoinContract{}.valid() &&
             parityGaps.valid() &&
            parityGaps.guestPcmOracleAvailable ==
                verificationOracle.guestPcmOracleAvailable &&
           resetSemantics.valid() &&
           resetGuardClock.valid() &&
             delegatedEventRouting.valid() &&
             delegatedPortRouting.valid() &&
            rendererHandoff.valid() &&
            globalTimelineMixBoundaryGated &&
            rendererEventDispatchBoundaryGated &&
            voiceRenderJoinBoundaryGated &&
            sysexVoiceJoinBoundaryGated &&
            manualMidiCoverage.valid();
  }

  // Central promotion gate for strict recreation readiness. Structural
  // validity intentionally remains usable while owner evidence is missing;
  // this stronger query cannot become true until the complete parity ledger
  // and the guest PCM oracle are both available.
  [[nodiscard]] constexpr bool strictReadinessReady() const noexcept {
    return valid() && parityGaps.strictReadinessReady() &&
        verificationOracle.strictGuestOracleReady();
  }

  [[nodiscard]] constexpr bool strictReadinessReady(
      const Vsc32VerificationReceipt& guestReceipt) const noexcept {
    return valid() && verificationOracle.strictGuestOracleReady() &&
        parityGaps.strictReadinessReady(guestReceipt);
  }
};

inline constexpr Vsc32FeatureContractSet vsc32FeatureContractDefaults{};

inline constexpr std::uint16_t vsc32StateSnapshotSchemaVersion = 3;

// Fixed-layout, pointer-free publication snapshot. A producer can build this
// off the audio thread and hand an immutable copy to a realtime instance; the
// snapshot contains no filesystem handles, owner-media pointers, or JUCE
// objects.
struct Vsc32StateSnapshot {
  std::uint16_t schemaVersion{vsc32StateSnapshotSchemaVersion};
  Vsc32FeatureContractSet featureContracts{};
  Vsc32PerformanceSettings performanceSettings{};
  Vsc32PerformancePresetId selectedPerformancePreset{
      Vsc32PerformancePresetId::defaultPreset};
  std::uint64_t performancePresetSelectionGeneration{};
  Vsc32SoundSet selectedSoundSet{Vsc32SoundSet::sc88Pro};
  std::uint64_t soundSetResetGeneration{};
  std::array<MidiChannelState, gsPartCount> parts{};
  std::array<GsModuleState, midiPortCount> modules{};
  GsSystemState system{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    if (schemaVersion != vsc32StateSnapshotSchemaVersion ||
        !featureContracts.valid() || !performanceSettings.valid() ||
        !Vsc32PerformancePresetSelectionState{
            selectedPerformancePreset, performancePresetSelectionGeneration}
             .valid() ||
        !Vsc32SoundSetSelectionState{selectedSoundSet,
                                     soundSetResetGeneration}.valid())
      return false;
    const auto validMap = [](const GsToneMap map) constexpr noexcept {
      return static_cast<std::uint8_t>(map) <=
          static_cast<std::uint8_t>(GsToneMap::sc8820);
    };
    const auto maskedBytesValid = [](const auto& values,
                                     const std::uint16_t mask) constexpr noexcept {
      for (std::size_t index = 0U; index < values.size(); ++index)
        if ((mask & (std::uint16_t{1U} << index)) != 0U &&
            values[index] >= 128U)
          return false;
      return true;
    };
    const auto validPart = [&validMap, &maskedBytesValid](
                               const MidiChannelState& part) constexpr noexcept {
      if (part.bankMsb >= 128U || part.bankLsb >= 128U ||
          part.tone.bankMsb >= 128U || part.tone.bankLsb >= 128U ||
          part.tone.program >= 128U || !validMap(part.tone.resolvedMap) ||
          part.receiveChannel > midiReceiveChannelOff || part.rhythmMap > 2U ||
          part.pitchBend > 16383U || part.pitchBendSensitivity > 127U ||
          part.masterFineTune > 16383U || part.keyboardRangeLow >
              part.keyboardRangeHigh || part.keyboardRangeHigh >= 128U ||
          part.cc1Controller >= 128U || part.cc2Controller >= 128U ||
          !validMap(part.toneMapNumber) || !validMap(part.selectedToneMap) ||
          static_cast<std::uint8_t>(part.assignMode) >
              static_cast<std::uint8_t>(GsAssignMode::fullMulti) ||
          !midiChannelModeValueValid(part.channelMode, part.channelModeValue) ||
          static_cast<std::uint8_t>(part.channelMode) <
              static_cast<std::uint8_t>(MidiChannelMode::omniOff) ||
          static_cast<std::uint8_t>(part.channelMode) >
              static_cast<std::uint8_t>(MidiChannelMode::poly))
        return false;
      for (const auto value : part.toneModify)
        if (value > 127U) return false;
      for (const auto value : part.scaleTuning)
        if (value > 127U) return false;
      return maskedBytesValid(part.flagBlockRaw, part.flagBlockWrittenMask) &&
             maskedBytesValid(part.voiceReserveRaw,
                              part.voiceReserveWrittenMask);
    };
    for (const auto& part : parts)
      if (!validPart(part)) return false;
    const auto validGlobal = [](const MidiGlobalState& global) constexpr noexcept {
      for (const auto value : global.masterTune)
        if (value >= 128U) return false;
      if (global.masterVolume >= 128U || global.masterKeyShift >= 128U ||
          global.masterPan >= 128U || global.universalMasterFineTune >= 16384U ||
          global.universalMasterCoarseTune >= 128U ||
          !std::all_of(global.universalReverbParameters.begin(),
                       global.universalReverbParameters.end(),
                       [](const std::uint8_t value) { return value < 128U; }) ||
          !std::all_of(global.universalChorusParameters.begin(),
                       global.universalChorusParameters.end(),
                       [](const std::uint8_t value) { return value < 128U; }) ||
          global.reverb.macro > 7U ||
          global.reverb.character > 7U ||
          global.reverb.preLowPassFilter > 7U || global.reverb.level >= 128U ||
          global.reverb.time >= 128U || global.reverb.delayFeedback >= 128U ||
          global.reverb.predelayTime >= 128U || global.chorus.macro > 7U ||
          global.chorus.preLowPassFilter > 7U || global.chorus.level >= 128U ||
          global.chorus.feedback >= 128U || global.chorus.delay >= 128U ||
          global.chorus.rate >= 128U || global.chorus.depth >= 128U ||
          global.chorus.sendToReverb >= 128U || global.chorus.sendToDelay >= 128U ||
          global.delay.macro > 9U || global.delay.preLowPassFilter > 7U ||
          global.delay.timeCenter >= 128U || global.delay.timeRatioLeft >= 128U ||
          global.delay.timeRatioRight >= 128U || global.delay.levelCenter >= 128U ||
          global.delay.levelLeft >= 128U || global.delay.levelRight >= 128U ||
          global.delay.level >= 128U || global.delay.feedback >= 128U ||
          global.delay.sendToReverb >= 128U || global.eq.lowFrequency > 1U ||
          global.eq.highFrequency > 1U || global.eq.lowGainDb < -64 ||
          global.eq.lowGainDb > 63 || global.eq.highGainDb < -64 ||
          global.eq.highGainDb > 63)
        return false;
      return true;
    };
    const auto validDrumKey = [](const GsDrumKeyState& key) constexpr noexcept {
      return key.playNote < 128U && key.level < 128U &&
             key.assignGroup < 128U && key.pan < 128U &&
             key.reverbSend < 128U && key.chorusSend < 128U &&
             key.delaySend < 128U;
    };
    for (const auto& module : modules) {
      if (!validGlobal(module.global)) return false;
      for (const auto& map : module.drumMaps)
        for (const auto& key : map.keys)
          if (!validDrumKey(key)) return false;
    }
    if (system.mode != GsSystemMode::singleModule &&
        system.mode != GsSystemMode::doubleModule)
      return false;
    for (const auto port : system.channelMessageRxPort)
      if (port >= midiPortCount) return false;
    return true;
  }

};

// Lock-free publication bridge for immutable snapshots.  The producer writes
// an inactive slot and then publishes one atomic sequence (generation + slot);
// consumers copy with a sequence check and never observe a partially-written
// snapshot.  Three slots prevent the immediately previous snapshot from being
// overwritten during a single consumer retry.
class Vsc32StatePublisher final {
public:
  static constexpr std::size_t slotCount =
      Vsc32StatePublicationContract::publicationSlotCount;

  Vsc32StatePublisher() noexcept {
    const Vsc32StateSnapshot initial{};
    writeSlot(0U, initial);
  }

  [[nodiscard]] bool publish(const Vsc32StateSnapshot& snapshot) noexcept {
    if (!snapshot.valid()) return false;
    const auto current = sequence_.load(std::memory_order_acquire);
    const auto currentSlot = Vsc32StatePublicationContract::decodeSlot(current);
    const auto nextSlot = (currentSlot + 1U) % slotCount;
    const auto currentGeneration =
        Vsc32StatePublicationContract::decodeGeneration(current);
    if (!Vsc32StatePublicationContract::generationCanAdvance(
            currentGeneration))
      return false;
    const auto generation = currentGeneration + 1U;
    const auto encoded = Vsc32StatePublicationContract::encodeSequence(
        generation, nextSlot);
    if (encoded == 0U) return false;
    writeSlot(nextSlot, snapshot);
    sequence_.store(encoded, std::memory_order_release);
    return true;
  }

  [[nodiscard]] bool read(Vsc32StateSnapshot& snapshot) const noexcept {
    for (std::size_t attempt = 0U; attempt < 8U; ++attempt) {
      const auto before = sequence_.load(std::memory_order_acquire);
      const auto slot = Vsc32StatePublicationContract::decodeSlot(before);
      if (slot >= slotCount) continue;
      readSlot(slot, snapshot);
      const auto after = sequence_.load(std::memory_order_acquire);
      if (before == after) return snapshot.valid();
    }
    return false;
  }

  [[nodiscard]] std::uint64_t generation() const noexcept {
    return Vsc32StatePublicationContract::decodeGeneration(
        sequence_.load(std::memory_order_acquire));
  }

private:
  struct AtomicSlot {
    std::array<std::atomic<std::uint8_t>, sizeof(Vsc32StateSnapshot)> bytes{};
  };

  void writeSlot(const std::size_t slot,
                 const Vsc32StateSnapshot& snapshot) noexcept {
    std::array<std::uint8_t, sizeof(Vsc32StateSnapshot)> bytes{};
    std::memcpy(bytes.data(), &snapshot, sizeof(snapshot));
    for (std::size_t index = 0U; index < bytes.size(); ++index)
      slots_[slot].bytes[index].store(bytes[index], std::memory_order_relaxed);
  }

  void readSlot(const std::size_t slot,
                Vsc32StateSnapshot& snapshot) const noexcept {
    std::array<std::uint8_t, sizeof(Vsc32StateSnapshot)> bytes{};
    for (std::size_t index = 0U; index < bytes.size(); ++index)
      bytes[index] = slots_[slot].bytes[index].load(std::memory_order_relaxed);
    std::memcpy(&snapshot, bytes.data(), sizeof(snapshot));
  }

  std::array<AtomicSlot, slotCount> slots_{};
  std::atomic<std::uint64_t> sequence_{};
};

static_assert(std::is_trivially_copyable_v<Vsc32FeatureContractSet>);
static_assert(std::is_standard_layout_v<Vsc32FeatureContractSet>);
static_assert(std::is_trivially_copyable_v<Vsc32ZoneResolutionResult>);
static_assert(std::is_standard_layout_v<Vsc32ZoneResolutionResult>);
static_assert(std::is_trivially_copyable_v<Vsc32SampleResolutionResult>);
static_assert(std::is_standard_layout_v<Vsc32SampleResolutionResult>);
static_assert(std::is_trivially_copyable_v<Vsc32SampleReadFrame>);
static_assert(std::is_standard_layout_v<Vsc32SampleReadFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32TvfRecurrenceFrame>);
static_assert(std::is_standard_layout_v<Vsc32TvfRecurrenceFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32TvfFilterStepFrame>);
static_assert(std::is_standard_layout_v<Vsc32TvfFilterStepFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32LfoRuntimeFrame>);
static_assert(std::is_standard_layout_v<Vsc32LfoRuntimeFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32GainRampFrame>);
static_assert(std::is_standard_layout_v<Vsc32GainRampFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32DrumRendererFrame>);
static_assert(std::is_standard_layout_v<Vsc32DrumRendererFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32DrumVoiceValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32DrumVoiceValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32PartRenderProjection>);
static_assert(std::is_standard_layout_v<Vsc32PartRenderProjection>);
static_assert(std::is_trivially_copyable_v<Vsc32RendererControlFrame>);
static_assert(std::is_standard_layout_v<Vsc32RendererControlFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32RendererEventJoinResult>);
static_assert(std::is_standard_layout_v<Vsc32RendererEventJoinResult>);
static_assert(std::is_trivially_copyable_v<Vsc32RendererEventDescriptor>);
static_assert(std::is_standard_layout_v<Vsc32RendererEventDescriptor>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceRenderRequest>);
static_assert(std::is_standard_layout_v<Vsc32VoiceRenderRequest>);
static_assert(std::is_trivially_copyable_v<Vsc32PitchJoinResult>);
static_assert(std::is_standard_layout_v<Vsc32PitchJoinResult>);
static_assert(std::is_trivially_copyable_v<Vsc32VoicePitchValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoicePitchValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceModulationValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoiceModulationValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceToneModifyValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoiceToneModifyValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoicePedalValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoicePedalValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceEffectValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoiceEffectValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceSelectorValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoiceSelectorValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceCursorValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoiceCursorValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoicePortamentoValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoicePortamentoValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoicePartValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoicePartValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceRenderValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoiceRenderValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceAudioJoinFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoiceAudioJoinFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceSampleAudioJoinFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoiceSampleAudioJoinFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32PitchTableValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32PitchTableValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32DrumAudioJoinFrame>);
static_assert(std::is_standard_layout_v<Vsc32DrumAudioJoinFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32SysExRendererFrame>);
static_assert(std::is_standard_layout_v<Vsc32SysExRendererFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32SysExTargetFrame>);
static_assert(std::is_standard_layout_v<Vsc32SysExTargetFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32PartFlagBlockFrame>);
static_assert(std::is_standard_layout_v<Vsc32PartFlagBlockFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceReserveFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoiceReserveFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32SysExDrumStateFrame>);
static_assert(std::is_standard_layout_v<Vsc32SysExDrumStateFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32SysExStateJoinResult>);
static_assert(std::is_standard_layout_v<Vsc32SysExStateJoinResult>);
static_assert(std::is_trivially_copyable_v<Vsc32SysExValueFrame>);
static_assert(std::is_standard_layout_v<Vsc32SysExValueFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32ToneModifyFrame>);
static_assert(std::is_standard_layout_v<Vsc32ToneModifyFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32ModulationRenderFrame>);
static_assert(std::is_standard_layout_v<Vsc32ModulationRenderFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32ToneModifyRenderFrame>);
static_assert(std::is_standard_layout_v<Vsc32ToneModifyRenderFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32PortamentoRenderFrame>);
static_assert(std::is_standard_layout_v<Vsc32PortamentoRenderFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32EffectTransitionFrame>);
static_assert(std::is_standard_layout_v<Vsc32EffectTransitionFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32EffectDispatcherFrame>);
static_assert(std::is_standard_layout_v<Vsc32EffectDispatcherFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32EffectTimingStepFrame>);
static_assert(std::is_standard_layout_v<Vsc32EffectTimingStepFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32EffectRampStepFrame>);
static_assert(std::is_standard_layout_v<Vsc32EffectRampStepFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32EffectControlTargetFrame>);
static_assert(std::is_standard_layout_v<Vsc32EffectControlTargetFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32RpnTuningFrame>);
static_assert(std::is_standard_layout_v<Vsc32RpnTuningFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32ParameterSelectorFrame>);
static_assert(std::is_standard_layout_v<Vsc32ParameterSelectorFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32EffectSwitchFrame>);
static_assert(std::is_standard_layout_v<Vsc32EffectSwitchFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32GlobalTuningFrame>);
static_assert(std::is_standard_layout_v<Vsc32GlobalTuningFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32GlobalEffectParameterFrame>);
static_assert(std::is_standard_layout_v<Vsc32GlobalEffectParameterFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32VoiceRenderFrame>);
static_assert(std::is_standard_layout_v<Vsc32VoiceRenderFrame>);
static_assert(std::is_trivially_copyable_v<Vsc32ProjectionBoundary>);
static_assert(std::is_standard_layout_v<Vsc32ProjectionBoundary>);
static_assert(std::is_trivially_copyable_v<Vsc32StateSnapshot>);
static_assert(std::is_standard_layout_v<Vsc32StateSnapshot>);

[[nodiscard]] inline Vsc32StateSnapshot captureVsc32StateSnapshot(
    const GsDeviceState& state,
    const Vsc32FeatureContractSet& featureContracts =
        vsc32FeatureContractDefaults,
    const Vsc32PerformanceSettings& performanceSettings = {},
    const Vsc32PerformancePresetId selectedPerformancePreset =
        Vsc32PerformancePresetId::defaultPreset,
    const std::uint64_t performancePresetSelectionGeneration = 0U,
    const Vsc32SoundSet selectedSoundSet = Vsc32SoundSet::sc88Pro,
    const std::uint64_t soundSetResetGeneration = 0U) noexcept {
  Vsc32StateSnapshot snapshot;
  snapshot.featureContracts = featureContracts;
  snapshot.performanceSettings = performanceSettings;
  snapshot.selectedPerformancePreset = selectedPerformancePreset;
  snapshot.performancePresetSelectionGeneration =
      performancePresetSelectionGeneration;
  snapshot.selectedSoundSet = selectedSoundSet;
  snapshot.soundSetResetGeneration = soundSetResetGeneration;
  snapshot.parts = state.parts();
  snapshot.system = state.system();
  for (std::size_t index = 0; index < midiPortCount; ++index)
    snapshot.modules[index] = state.module(index);
  return snapshot;
}

[[nodiscard]] inline Vsc32StateSnapshot captureVsc32StateSnapshot(
    const Vsc32RealtimeProjectionCache& cache,
    const Vsc32FeatureContractSet& featureContracts =
        vsc32FeatureContractDefaults,
    const Vsc32PerformanceSettings& performanceSettings = {}) noexcept {
  return captureVsc32StateSnapshot(
      cache.state(), featureContracts, performanceSettings,
      cache.selectedPerformancePreset(),
      cache.performancePresetSelectionGeneration(),
      cache.selectedSoundSet(), cache.soundSetResetGeneration());
}

} // namespace gehenna::adel::backends
