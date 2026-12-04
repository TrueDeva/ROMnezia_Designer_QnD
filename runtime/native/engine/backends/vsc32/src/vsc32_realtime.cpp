#include "gehenna/adel/backends/vsc32_realtime.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <type_traits>

namespace gehenna::adel::backends {
namespace {

// Original Win9x host rate map supplies pitch origins -1200/0/+1200 cents
// at 44100/22050/11025 Hz. This is a 22050 Hz PCM reference clock, not the
// unrelated 32000-scaled effect constants used elsewhere in the driver.
constexpr double kVsc32PcmRate = 22050.0;
constexpr float kNativeDirectOut = 1.26F; // vsc88.ini DirectOut=126 / 100
constexpr float kNativeTvfLfoScale = 0.25F; // TvfLfoDepth=25 / 100
// DAT_001A29F8, normalized from owner physical part order (10,1..9,11..16)
// to ADEL's zero-based MIDI part order.
constexpr std::array<std::uint8_t, 16U> kNativeVoiceReserve{};
constexpr std::array<std::uint8_t, 16U> kNativeDescendingParts{};

// AAFE2's normal GS resolver rejects these 30 (bank, zero-based program)
// pairs before reading the DAT variation word (owner 19EB20/1AB07E..EB).
// GM compatibility mode uses a separate 10-way selector and remains an
// explicitly open protocol join; this table describes normal GS only.
constexpr std::array<std::array<std::uint8_t, 2U>, 30U> kNativeGsToneDenials{};

float nativeExponent(const Vsc32PreparedBank& bank, const float cents) noexcept {
  if (bank.tvfCutoffFactorsPresent) {
    const Vsc32NativeExponentTables tables{
        bank.tvfCutoffLowFactors, bank.tvfCutoffHighFactors,
        bank.tvfCutoffPositiveOctaves, bank.tvfCutoffNegativeOctaves};
    if (const auto ratio = vsc32NativePitchRatioFromTables(cents, tables);
        ratio.has_value()) return *ratio;
  }
  // Explicit mathematical subset when an owner driver was not supplied.
  // This fallback is not advertised as original float-table bit parity.
  return vsc32TvfCutoffConvert(cents);
}

float partLevel(const std::uint8_t value) noexcept {
  const auto ratio = static_cast<float>(value) / 127.0F;
  return ratio * ratio;
}

float masterLevel(const std::uint8_t value) noexcept {
  const auto ratio = static_cast<double>(value) / 127.0;
  return static_cast<float>(ratio * static_cast<float>(ratio));
}

std::size_t bindingIndex(const std::uint8_t program,
                         const std::uint8_t note,
                         const std::uint8_t bankMsb) noexcept {
  return (static_cast<std::size_t>(bankMsb) * 128U + program) * 128U + note;
}

constexpr bool drumOverride(const std::uint16_t mask,
                            const unsigned parameter) noexcept {
  return parameter < 16U && (mask & (std::uint16_t{1U} << parameter)) != 0U;
}

GsDrumKeyState resolveDrumKey(
    const Vsc32PreparedBank* bank, const std::size_t map,
    const std::size_t note, const GsDrumKeyState& overrides,
    const std::uint8_t kitIndex) noexcept {
  auto result = overrides;
  if (bank == nullptr || !bank->drumDefinitionsPresent || map >=
          Vsc32PreparedBank::drumDefinitionMapCount || note >=
          Vsc32PreparedBank::drumDefinitionKeyCount)
    return result;
  const auto& definition = bank->drumDefinitionsOwnerDerived &&
          bank->topology.drumProgramTablePresent &&
          kitIndex < bank->topology.drumKits.size()
      ? bank->topology.drumKits[kitIndex].keys[note]
      : bank->drumDefinitions[map * Vsc32PreparedBank::drumDefinitionKeyCount + note];
  if (!drumOverride(overrides.overrideMask, 1U))
    result.playNote = definition.playNote;
  if (!drumOverride(overrides.overrideMask, 10U))
    result.pitchCoarse = definition.pitchCoarse;
  if (!drumOverride(overrides.overrideMask, 2U))
    result.level = definition.level;
  if (!drumOverride(overrides.overrideMask, 3U))
    result.assignGroup = definition.assignGroup;
  if (!drumOverride(overrides.overrideMask, 4U))
    result.pan = definition.pan;
  if (!drumOverride(overrides.overrideMask, 5U))
    result.reverbSend = definition.reverbSend;
  if (!drumOverride(overrides.overrideMask, 6U))
    result.chorusSend = definition.chorusSend;
  if (!drumOverride(overrides.overrideMask, 7U))
    result.receiveNoteOff = definition.receiveNoteOff != 0U;
  if (!drumOverride(overrides.overrideMask, 8U))
    result.receiveNoteOn = definition.receiveNoteOn != 0U;
  if (!drumOverride(overrides.overrideMask, 9U))
    result.delaySend = definition.delaySend;
  return result;
}

} // namespace

Vsc32DryEngine::Vsc32DryEngine(
    const std::span<const Vsc32PreparedBank> banks,
    const double sampleRate,
    const std::uint32_t maximumBlockSize,
    const Vsc32Profile profile) noexcept
  : banks_(banks), sampleRate_(sampleRate), profile_(profile),
    maximumBlockSize_(maximumBlockSize),
    effects_(std::make_unique<Vsc32EffectRack>(sampleRate)) {
  for (const auto& mode : vsc32RateModes())
    if (std::abs(sampleRate_ - mode.sampleRate) < 0.5)
      nativeBlockFrames_ = mode.blockFrames;
  reset();
}

void Vsc32DryEngine::selectProfile(const Vsc32Profile profile) noexcept {
  if (profile == profile_ || static_cast<unsigned>(profile) >
                                static_cast<unsigned>(Vsc32Profile::sc88pro))
    return;
  profile_ = profile;
  reset();
}

std::size_t Vsc32DryEngine::stateSize() const noexcept {
  return sizeof(StateBlob);
}

StateStatus Vsc32DryEngine::serializeState(
    const std::span<std::byte> output) const noexcept {
  if (output.size() < sizeof(StateBlob)) return StateStatus::invalidBuffer;
  // Effect history is intentionally part of the snapshot, so StateBlob is
  // hundreds of KiB. Keep the control-plane snapshot off the legacy thread
  // stack; render() never calls this path.
  // Avoid aggregate-brace initialization here: MSVC may materialize a
  // ~470 KiB zero temporary on the caller's legacy-sized stack before moving
  // it into the heap allocation.
  const std::unique_ptr<StateBlob> blob(new (std::nothrow) StateBlob);
  if (blob == nullptr) return StateStatus::invalidBuffer;
  std::memset(blob.get(), 0, sizeof(*blob));
  blob->magic = kStateMagic;
  blob->version = kStateVersion;
  blob->bytes = static_cast<std::uint32_t>(sizeof(StateBlob));
  blob->sampleRate = sampleRate_;
  blob->profile = profile_;
  blob->nextStartOrder = nextStartOrder_;
  blob->nextListOrder = nextListOrder_;
  blob->voiceStealCount = voiceStealCount_;
  blob->state = state_.snapshot();
  blob->sustain = sustain_;
  blob->sostenuto = sostenuto_;
  blob->voiceReserve = voiceReserve_;
  blob->controlFrame = controlFrame_;
  blob->globalFineTuneCents = globalFineTuneCents_;
  blob->globalCoarseTuneCents = globalCoarseTuneCents_;
  blob->selectedDrumKits = selectedDrumKits_;
  blob->nativeKeyMap = nativeKeyMap_;
  blob->nativeParameterSelect = nativeParameterSelect_;
  blob->lastPortamentoNote = lastPortamentoNote_;
  blob->controllers = controllers_;
  blob->channelIngress = channelIngress_;
  blob->noteOffDebt = noteOffDebt_;
  blob->polyphonic = polyphonic_;
  for (std::size_t index = 0U; index < voices_.size(); ++index) {
    const auto& source = voices_[index];
    auto& target = blob->voices[index];
    target.bankProfile = source.bank == nullptr
      ? 0xffU : static_cast<std::uint8_t>(source.bank->profile);
    target.sampleIndex = source.sampleIndex;
    target.toneIndex = source.toneIndex;
    target.partialIndex = source.partialIndex;
    target.channel = source.channel;
    target.note = source.note;
    target.pitchedNote = source.pitchedNote;
    target.startOrder = source.startOrder;
    target.listOrder = source.listOrder;
    target.groupId = source.groupId;
    target.phase = source.phase;
    target.baseIncrement = source.baseIncrement;
    target.increment = source.increment;
    target.pitchBaseCents = source.pitchBaseCents;
    target.pitchRuntimeCents = source.pitchRuntimeCents;
    target.pitchEnvelopeCents = source.pitchEnvelopeCents;
    target.pitchPortamentoCents = source.pitchPortamentoCents;
    target.pitchLfoDepthCents = source.pitchLfoDepthCents;
    target.pitchEnvelopeLevels = source.pitchEnvelopeLevels;
    target.pitchEnvelopeDurations = source.pitchEnvelopeDurations;
    target.pitchEnvelopeSteps = source.pitchEnvelopeSteps;
    target.pitchEnvelopeStage = source.pitchEnvelopeStage;
    target.pitchEnvelopeTick = source.pitchEnvelopeTick;
    target.pitchEnvelopeEnabled = source.pitchEnvelopeEnabled;
    target.portamentoSelector = source.portamentoSelector;
    target.portamentoSource = source.portamentoSource;
    target.portamentoEnabled = source.portamentoEnabled;
    target.portamentoDuration = source.portamentoDuration;
    target.portamentoTargetCents = source.portamentoTargetCents;
    target.portamentoStepCents = source.portamentoStepCents;
    target.portamentoTick = source.portamentoTick;
    target.nativePhaseQ15 = source.nativePhaseQ15;
    target.nativeIncrementQ15 = source.nativeIncrementQ15;
    target.partialPitchCents = source.partialPitchCents;
    target.gain = source.gain;
    target.envelopeLevel = source.envelopeLevel;
    target.rankingScore = source.rankingScore;
    target.envelopeStep = source.envelopeStep;
    target.drumVoice = source.drumVoice;
    target.drumPan = source.drumPan;
    target.drumReverbSend = source.drumReverbSend;
    target.drumChorusSend = source.drumChorusSend;
    target.drumDelaySend = source.drumDelaySend;
    target.drumLevel = source.drumLevel;
    target.drumAssignGroup = source.drumAssignGroup;
    target.tva = source.tva.snapshot();
    target.tvf = source.tvf;
    target.tvfBaseScale = source.tvfBaseScale;
    target.tvfVelocityModulation = source.tvfVelocityModulation;
    target.tvfBaseCutoffDomain = source.tvfBaseCutoffDomain;
    target.tvfBaseVoiceDomain = source.tvfBaseVoiceDomain;
    target.tvfEnvelopeDepth = source.tvfEnvelopeDepth;
    target.tvfLfoDepth = source.tvfLfoDepth;
    target.tvfEnvelope = source.tvfEnvelope;
    target.tvfEnvelopeState = source.tvfEnvelopeState;
    target.tvfEnvelopeEnabled = source.tvfEnvelopeEnabled;
    target.tvfCoefficient = source.tvfCoefficient;
    target.tvfCutoffHz = source.tvfCutoffHz;
    target.tvfFilterState = source.tvfFilterState;
    target.tvfPacked = source.tvfPacked;
    target.tvfPackedParameters = source.tvfPackedParameters;
    target.tvfD4E10Lane = source.tvfD4E10Lane;
    target.tvfD4E10OwnerEnabled = source.tvfD4E10OwnerEnabled;
    target.lfo = source.lfo;
    target.lfoPhaseDenominator = source.lfoPhaseDenominator;
    target.lfoUpdateInterval = source.lfoUpdateInterval;
    target.lfoFadeStep = source.lfoFadeStep;
    target.lfoWaveform = source.lfoWaveform;
    target.tvfFilterEnabled = source.tvfFilterEnabled;
    target.sameKeyMark = source.sameKeyMark;
    target.sustained = source.sustained;
    target.sostenutoHeld = source.sostenutoHeld;
    target.keyReleased = source.keyReleased;
    target.pendingAdmission = source.pendingAdmission;
    target.active = source.active;
  }
  if (effects_ != nullptr) effects_->snapshot(blob->effects);
  std::memcpy(output.data(), blob.get(), sizeof(*blob));
  return StateStatus::ok;
}

StateStatus Vsc32DryEngine::deserializeState(
    const std::span<const std::byte> input) noexcept {
  if (input.size() != sizeof(StateBlob)) return StateStatus::invalidBuffer;
  const std::unique_ptr<StateBlob> blob(new (std::nothrow) StateBlob);
  if (blob == nullptr) return StateStatus::invalidBuffer;
  std::memcpy(blob.get(), input.data(), sizeof(*blob));
  if (blob->magic != kStateMagic || blob->version != kStateVersion ||
      blob->bytes != sizeof(StateBlob) ||
      !std::isfinite(blob->sampleRate) ||
      std::abs(blob->sampleRate - sampleRate_) >= 0.5 ||
      blob->controlFrame >= nativeBlockFrames_ ||
      !std::isfinite(blob->globalFineTuneCents) ||
      !std::isfinite(blob->globalCoarseTuneCents) ||
      blob->nextListOrder == 0U ||
      static_cast<unsigned>(blob->profile) >
          static_cast<unsigned>(Vsc32Profile::sc88pro) ||
      effects_ == nullptr ||
      !std::isfinite(blob->effects.sampleRate) ||
      std::abs(blob->effects.sampleRate - sampleRate_) >= 0.5)
    return StateStatus::incompatibleState;

  for (const auto& controller : blob->controllers)
    if (!vsc32ControllerStateValid(controller)) return StateStatus::incompatibleState;
  for (const auto& ingress : blob->channelIngress)
    if (ingress.parameterSelect > 0x3fffU || ingress.dataEntry > 0x3fffU ||
        ingress.dataEntryMsb > 127U || ingress.dataEntryLsb > 127U ||
        ingress.dataEntryMsb != static_cast<std::uint8_t>(ingress.dataEntry >> 7U))
      return StateStatus::incompatibleState;
  for (std::size_t part = 0U; part < blob->controllers.size(); ++part)
    if (blob->nativeParameterSelect[part] != blob->controllers[part].parameterSelect)
      return StateStatus::incompatibleState;

  std::array<const Vsc32PreparedBank*, vsc32MaximumVoices> resolvedBanks{};
  for (std::size_t index = 0U; index < voices_.size(); ++index) {
    const auto& source = blob->voices[index];
    if (!source.active) continue;
    if (source.bankProfile >= 3U) return StateStatus::incompatibleState;
    const auto profile = static_cast<Vsc32Profile>(source.bankProfile);
    for (const auto& bank : banks_)
      if (bank.profile == profile) {
        resolvedBanks[index] = &bank;
        break;
      }
    if (resolvedBanks[index] == nullptr ||
        source.sampleIndex == vsc32MissingSample ||
        source.sampleIndex >= resolvedBanks[index]->topology.samples.size() ||
        source.toneIndex >= resolvedBanks[index]->topology.tones.size() ||
        source.partialIndex >= 2U || source.channel >= 16U ||
        source.note >= 128U || source.pitchedNote >= 128U ||
        source.listOrder == 0U || source.listOrder >= blob->nextListOrder ||
        !std::isfinite(source.pitchBaseCents) ||
        !std::isfinite(source.pitchRuntimeCents) ||
        !std::isfinite(source.rankingScore) ||
        !std::isfinite(source.tvfBaseVoiceDomain) ||
        !std::isfinite(source.tvfBaseCutoffDomain))
      return StateStatus::incompatibleState;
    for (std::size_t previous = 0U; previous < index; ++previous)
      if (blob->voices[previous].active &&
          blob->voices[previous].listOrder == source.listOrder)
        return StateStatus::incompatibleState;
  }

  // Voice contains the full scalar TVA/TVF/effect recipe. Keep the temporary
  // restore image off the legacy host stack; adding owner-accurate
  // portamento ramp lanes must not turn deserializeState into a stack-overflow
  // hazard on the 32-bit-era footprint this contract is replacing.
  const std::unique_ptr<std::array<Voice, vsc32MaximumVoices>> restored(
      new (std::nothrow) std::array<Voice, vsc32MaximumVoices>{});
  if (restored == nullptr) return StateStatus::invalidBuffer;
  for (std::size_t index = 0U; index < restored->size(); ++index) {
    const auto& source = blob->voices[index];
    auto& target = (*restored)[index];
    target.bank = resolvedBanks[index];
    target.sampleIndex = source.sampleIndex;
    target.toneIndex = source.toneIndex;
    target.partialIndex = source.partialIndex;
    target.channel = source.channel;
    target.note = source.note;
    target.pitchedNote = source.pitchedNote;
    target.startOrder = source.startOrder;
    target.listOrder = source.listOrder;
    target.groupId = source.groupId;
    target.phase = source.phase;
    target.baseIncrement = source.baseIncrement;
    target.increment = source.increment;
    target.pitchBaseCents = source.pitchBaseCents;
    target.pitchRuntimeCents = source.pitchRuntimeCents;
    target.pitchEnvelopeCents = source.pitchEnvelopeCents;
    target.pitchPortamentoCents = source.pitchPortamentoCents;
    target.pitchLfoDepthCents = source.pitchLfoDepthCents;
    target.pitchEnvelopeLevels = source.pitchEnvelopeLevels;
    target.pitchEnvelopeDurations = source.pitchEnvelopeDurations;
    target.pitchEnvelopeSteps = source.pitchEnvelopeSteps;
    target.pitchEnvelopeStage = source.pitchEnvelopeStage;
    target.pitchEnvelopeTick = source.pitchEnvelopeTick;
    target.pitchEnvelopeEnabled = source.pitchEnvelopeEnabled;
    target.portamentoSelector = source.portamentoSelector;
    target.portamentoSource = source.portamentoSource;
    target.portamentoEnabled = source.portamentoEnabled;
    target.portamentoDuration = source.portamentoDuration;
    target.portamentoTargetCents = source.portamentoTargetCents;
    target.portamentoStepCents = source.portamentoStepCents;
    target.portamentoTick = source.portamentoTick;
    target.nativePhaseQ15 = source.nativePhaseQ15;
    target.nativeIncrementQ15 = source.nativeIncrementQ15;
    target.partialPitchCents = source.partialPitchCents;
    target.gain = source.gain;
    target.envelopeLevel = source.envelopeLevel;
    target.rankingScore = source.rankingScore;
    target.envelopeStep = source.envelopeStep;
    target.drumVoice = source.drumVoice;
    target.drumPan = source.drumPan;
    target.drumReverbSend = source.drumReverbSend;
    target.drumChorusSend = source.drumChorusSend;
    target.drumDelaySend = source.drumDelaySend;
    target.drumLevel = source.drumLevel;
    target.drumAssignGroup = source.drumAssignGroup;
    target.tva.restore(source.tva);
    target.tvf = source.tvf;
    target.tvfBaseScale = source.tvfBaseScale;
    target.tvfVelocityModulation = source.tvfVelocityModulation;
    target.tvfBaseCutoffDomain = source.tvfBaseCutoffDomain;
    target.tvfBaseVoiceDomain = source.tvfBaseVoiceDomain;
    target.tvfEnvelopeDepth = source.tvfEnvelopeDepth;
    target.tvfLfoDepth = source.tvfLfoDepth;
    target.tvfEnvelope = source.tvfEnvelope;
    target.tvfEnvelopeState = source.tvfEnvelopeState;
    target.tvfEnvelopeEnabled = source.tvfEnvelopeEnabled;
    target.tvfCoefficient = source.tvfCoefficient;
    target.tvfCutoffHz = source.tvfCutoffHz;
    target.tvfFilterState = source.tvfFilterState;
    target.tvfPacked = source.tvfPacked;
    target.tvfPackedParameters = source.tvfPackedParameters;
    target.tvfD4E10Lane = source.tvfD4E10Lane;
    target.tvfD4E10OwnerEnabled = source.tvfD4E10OwnerEnabled;
    target.lfo = source.lfo;
    target.lfoPhaseDenominator = source.lfoPhaseDenominator;
    target.lfoUpdateInterval = source.lfoUpdateInterval;
    target.lfoFadeStep = source.lfoFadeStep;
    target.lfoWaveform = source.lfoWaveform;
    target.tvfFilterEnabled = source.tvfFilterEnabled;
    target.sameKeyMark = source.sameKeyMark;
    target.sustained = source.sustained;
    target.sostenutoHeld = source.sostenutoHeld;
    target.keyReleased = source.keyReleased;
    target.pendingAdmission = source.pendingAdmission;
    target.active = source.active;
  }
  state_.restore(blob->state);
  sustain_ = blob->sustain;
  sostenuto_ = blob->sostenuto;
  voiceReserve_ = blob->voiceReserve;
  controlFrame_ = blob->controlFrame;
  selectedDrumKits_ = blob->selectedDrumKits;
  globalFineTuneCents_ = blob->globalFineTuneCents;
  globalCoarseTuneCents_ = blob->globalCoarseTuneCents;
  profile_ = blob->profile;
  nativeKeyMap_ = blob->nativeKeyMap;
  nativeParameterSelect_ = blob->nativeParameterSelect;
  lastPortamentoNote_ = blob->lastPortamentoNote;
  controllers_ = blob->controllers;
  channelIngress_ = blob->channelIngress;
  noteOffDebt_ = blob->noteOffDebt;
  polyphonic_ = blob->polyphonic;
  voices_ = *restored;
  nextStartOrder_ = blob->nextStartOrder;
  nextListOrder_ = blob->nextListOrder;
  voiceStealCount_ = blob->voiceStealCount;
  effects_->restore(blob->effects);
  return StateStatus::ok;
}

const Vsc32PreparedBank* Vsc32DryEngine::selectBank(
    const MidiChannelState& part) const noexcept {
  if (banks_.empty()) return nullptr;
  Vsc32Profile requested = profile_;
  // VSC 3.2 opens on its SC-88Pro-compatible set. A "selected" map is the
  // profile default; only an explicit map number routes to SC-55/SC-88/Pro.
  // This preserves the owner panel's default while still honoring GS map
  // selection messages.
  if (part.toneMapNumber != GsToneMap::selected) {
    switch (part.tone.resolvedMap) {
      case GsToneMap::sc55: requested = Vsc32Profile::sc55; break;
      case GsToneMap::sc88: requested = Vsc32Profile::sc88; break;
      case GsToneMap::sc88Pro: requested = Vsc32Profile::sc88pro; break;
      default: break;
    }
  }
  for (const auto& bank : banks_)
    if (bank.profile == requested) return &bank;
  // A prepared family normally contains all three profiles. Keep a
  // deterministic fallback for reduced test models.
  return &banks_.front();
}

Vsc32DryEngine::Voice* Vsc32DryEngine::allocateVoice(
    const std::uint8_t requestedPart, const std::size_t protectedVoice) noexcept {
  for (auto& voice : voices_)
    if (!voice.active) return &voice;
  std::array<unsigned, 16U> occupancy{};
  for (const auto& voice : voices_)
    if (voice.active) ++occupancy[voice.channel];
  // A5449 adds the second-partial protection boolean to EVERY scanned
  // reserve; its requested-part and final fallbacks are separate rules.
  const auto protectedCount = protectedVoice < voices_.size() ? 1U : 0U;
  int selectedPart = -1;
  for (const auto part : kNativeDescendingParts)
    if (occupancy[part] > static_cast<unsigned>(voiceReserve_[part]) + protectedCount) {
      selectedPart = part;
      break;
    }
  if (selectedPart < 0 && occupancy[requestedPart] > protectedCount)
    selectedPart = requestedPart;
  for (const auto part : kNativeDescendingParts)
    if (selectedPart < 0 && occupancy[part] != 0U &&
        !(protectedCount != 0U && part == requestedPart && occupancy[part] == 1U))
      selectedPart = part;
  if (selectedPart < 0) return nullptr;
  const auto& partState = state_.part(0U, static_cast<std::uint8_t>(selectedPart));
  const auto* bank = selectBank(partState);
  bool ranked = false;
  if (!partState.drumPart() && bank != nullptr) {
    const auto binding = bindingIndex(partState.tone.program, 60U,
                                      partState.tone.bankMsb);
    if (binding < bank->voiceToneIndices.size()) {
      const auto tone = bank->voiceToneIndices[binding];
      if (tone < bank->topology.tones.size() &&
          bank->topology.tones[tone].record.size() > 0x0dU)
        ranked = (std::to_integer<unsigned>(
            bank->topology.tones[tone].record[0x0dU]) & 1U) != 0U;
    }
  }
  const auto candidate = [&](const int listClass,
                             const float threshold = 1000.0F) noexcept -> Voice* {
    Voice* best = nullptr;
    Voice* marked = nullptr;
    for (std::size_t index = 0U; index < voices_.size(); ++index) {
      auto& voice = voices_[index];
      const auto voiceClass = voice.keyReleased ? (voice.sustained ? 1 : 0) : 2;
      if (!voice.active || index == protectedVoice ||
          voice.channel != selectedPart || voiceClass != listClass) continue;
      // A5792 scans PREV (oldest class entry) and returns the first marked
      // record. Unmarked values qualify only STRICTLY below the threshold;
      // equality and unordered NaN comparisons cannot fabricate a victim.
      if (ranked && voice.sameKeyMark) {
        if (marked == nullptr || voice.listOrder < marked->listOrder) marked = &voice;
        continue;
      }
      if (ranked && !(voice.rankingScore < threshold)) continue;
      if (best == nullptr || (ranked && voice.rankingScore != best->rankingScore
              ? voice.rankingScore < best->rankingScore
              : voice.listOrder < best->listOrder))
        best = &voice;
    }
    return marked == nullptr ? best : marked;
  };
  auto* selected = candidate(0);
  if (selected == nullptr) {
    selected = candidate(1);
    auto* keyDown = candidate(2, ranked && selected != nullptr
        ? selected->rankingScore : 1000.0F);
    if (selected == nullptr ||
        (ranked && !selected->sameKeyMark && keyDown != nullptr &&
         (keyDown->sameKeyMark || keyDown->rankingScore < selected->rankingScore)))
      selected = keyDown;
  }
  // A5449 returns null at 1A572E/1A578B when every ranked score is rejected.
  // A4F80 then skips this partial; it does not steal an arbitrary pool entry.
  if (selected == nullptr) return nullptr;
  ++voiceStealCount_;
  const bool linked = std::any_of(voices_.begin(), voices_.end(),
      [selected](const Voice& other) {
        return &other != selected && other.active && other.groupId == selected->groupId;
      });
  // The debt producer is poly-only and key-down-only, and a surviving
  // linked partial still receives the original noteoff instead of debt.
  if (polyphonic_[selected->channel] && !selected->keyReleased && !linked)
    ++noteOffDebt_[selected->channel][selected->note]; // native uint8 wraps
  // A5449 detaches the victim's linked partial and removes ONE record from
  // the pool/list. Its partner survives independently; chain-killing belongs
  // to the separate same-key/assign-group paths, not capacity stealing.
  selected->active = false;
  return selected;
}

void Vsc32DryEngine::configureVoiceTva(
    Voice& voice, const Vsc32DefinitionTopology::ToneRecord::Partial& partial,
    const std::uint8_t nativeKeyByte,
    const std::uint8_t velocityParameter) noexcept {
  const auto source = vsc32TvaSourceContract(partial);
  const auto& nativeTables = vsc32NativeLookupTables();
  Vsc32TvaParameters parameters;
  parameters.targets = source.targetFloats;
  const auto& part = state_.part(0U, voice.channel);
  parameters.baseGain = vsc32NativeTvaBaseGain(voice.gain,
      partLevel(part.volume), partLevel(part.expression),
      masterLevel(state_.module(0U).global.masterVolume), kNativeDirectOut, 1.0F);
  parameters.lfoDepth = vsc32NativeTvaLfoDepth(
      partial.tvaLfoSelector48, 0.0F, 0.007874016F, kNativeDirectOut);
  parameters.shapeMask = vsc32NativeTvaShapeMask(source.durationSelectors);
  for (std::size_t index = 0U; index < parameters.durations.size(); ++index) {
    const auto release = index == 4U;
    const auto rawSelector = source.durationSelectors[index];
    const auto keyFollow = release ? partial.tvaReleaseKeyFollow
                                   : partial.tvaAttackKeyFollow;
    // A4C07's fourth argument is the initialized PART +0x54..58 lane,
    // not the similarly positioned bytes in the partial record.
    const auto modulationSource = index == 0U ? part.toneModify[4U] :
                                  index == 1U ? part.toneModify[5U] :
                                  index == 4U ? part.toneModify[6U] : 64U;
    const auto selector = static_cast<std::uint8_t>(std::clamp(
        (static_cast<int>(rawSelector & 0x7fU) - 0x80) +
          static_cast<int>(modulationSource) * 2,
        0, 127));
    const auto mapSelector = release ? partial.tvaReleaseMapSelector
                                    : partial.tvaAttackMapSelector;
    const std::span<const std::uint8_t> maps = release
        ? std::span<const std::uint8_t>(voice.bank->tvaReleaseMapRows)
        : std::span<const std::uint8_t>(voice.bank->tvaAttackMapRows);
    const auto map = voice.bank->tvaDurationMapsPresent && mapSelector < 16U
        ? maps.subspan(static_cast<std::size_t>(mapSelector) * 128U, 128U)
        : vsc32NativeTvaDurationMap(mapSelector, release, nativeTables);
    // A7260 already returns native control ticks (125/250/500 frames at
    // 11.025/22.05/44.1 kHz), not a count of output audio frames.
    parameters.durations[index] = map.empty() ? 0U :
        static_cast<std::uint16_t>(vsc32NativeA7260Duration(
            selector, nativeKeyByte, map, keyFollow,
            nativeTables.tvaIndex, nativeTables.tvaDurationCurve) & 0xffffU);
    if (index < 2U)
      parameters.durations[index] = vsc32NativeTvaTimePostprocess(
          parameters.durations[index], velocityParameter,
          index == 0U ? partial.tvaAttackVelocitySource
                      : partial.tvaDecayVelocitySource);
  }
  std::array<float, 5U> linearSteps{};
  std::array<float, 5U> curveScales{};
  std::array<float, 5U> curveBases{};
  for (std::size_t index = 0U; index < 4U; ++index) {
    const auto denominator = static_cast<float>(
        std::max<std::uint16_t>(1U, parameters.durations[index]));
    linearSteps[index] = (parameters.targets[index + 1U] - parameters.targets[index]) /
                         std::max(1.0F, denominator);
    curveScales[index] = 1.0F / std::max(1.0F, denominator);
    // Original initializer stores the next-minus-current delta, not the
    // next absolute target. Negative deltas are essential for decay.
    curveBases[index] = parameters.targets[index + 1U] - parameters.targets[index];
  }
  linearSteps[4] = -parameters.targets[4] /
                   std::max(1.0F, static_cast<float>(parameters.durations[4]));
  curveScales[4] = 1.0F /
                    std::max(1.0F, static_cast<float>(parameters.durations[4]));
  curveBases[4] = -parameters.targets[4];
  voice.tva.configure(parameters, linearSteps, curveScales, curveBases, 0.0F);
  voice.envelopeLevel = voice.tva.gain();
}

Vsc32ControllerAggregates Vsc32DryEngine::controllerAggregates(
    const Voice& voice) const noexcept {
  auto result = controllers_[voice.channel].aggregates;
  if (voice.bank != nullptr && voice.bank->privateCallbackStatesPresent) {
    // Explicit captured rows already contain complete sums/products. They
    // replace the corresponding dynamic lane; adding MW/PB again is wrong.
    const auto& captured = voice.bank->privateCallbackStates[voice.channel];
    result = {captured.pitchBaseAggregate2f8, captured.tvaGainAggregate300,
        captured.lfoPhaseAggregate308, captured.pitchLfoAggregate310,
        captured.tvaLfoAggregate318, captured.tvfBaseAggregate320,
        captured.tvfLfoAggregate328};
  }
  return result;
}

bool Vsc32DryEngine::configureVoicePrivateCallbacks(
    Voice& voice,
    const Vsc32DefinitionTopology::ToneRecord::Partial& partial,
    const std::uint8_t tonePhaseSelector) noexcept {
  if (voice.bank == nullptr ||
      voice.channel >= Vsc32PreparedBank::privateCallbackStateCount)
    return false;

  const auto* captured = voice.bank->privateCallbackStatesPresent
      ? &voice.bank->privateCallbackStates[voice.channel] : nullptr;
  const auto aggregate = controllerAggregates(voice);
  Vsc32NativeDrumCallbackInputs inputs{};
  // FUN_001AD7B0 writes the note-specific pitch result to node +0x30 before
  // FUN_001AD90D; the already-admitted native pitch base is that same
  // pointer-free scalar, so do not discard it when the private row is active.
  inputs.pitchBaseVoice30 = voice.pitchBaseCents;
  inputs.pitchBaseState2f8 = aggregate.pitchCents;
  inputs.pitchBaseGlobal3834 = captured == nullptr ? 0.0F : captured->globalPitch3834;
  inputs.pitchBaseGlobal3824 = captured == nullptr ? 0.0F : captured->globalPitch3824;
  inputs.tvfBaseState320 = aggregate.tvfCutoff;
  inputs.tvfBaseVoice3c = voice.tvfBaseVoiceDomain;
  const auto& part = state_.part(0U, voice.channel);
  inputs.tvaBaseVoice34 = voice.gain;
  inputs.tvaBaseState40 = partLevel(part.volume);
  inputs.tvaBaseState48 = partLevel(part.expression);
  inputs.tvaBaseGlobal38284 = (captured == nullptr ? 1.0F : captured->globalTvaScale38284) *
      masterLevel(state_.module(0U).global.masterVolume);
  inputs.tvaBaseGlobal3a578 = captured == nullptr ? kNativeDirectOut : captured->globalScale3a578;
  inputs.tvaBaseState300 = aggregate.tvaGain;
  inputs.lfoPhaseTone0f = tonePhaseSelector;
  inputs.lfoPhaseState4d = part.toneModify[0U];
  inputs.lfoPhaseState308 = aggregate.lfoRate;
  inputs.pitchLfoTone0e = partial.pitchLfoTone0e;
  inputs.pitchLfoState4e = part.toneModify[1U];
  inputs.pitchLfoState310 = aggregate.pitchLfo;
  inputs.tvfLfoSelector2a = partial.tvfSource2a;
  inputs.tvfLfoGlobal2fb6c = captured == nullptr ? kNativeTvfLfoScale : captured->globalTvfScale2fb6c;
  inputs.tvfLfoState328 = aggregate.tvfLfo;
  inputs.tvaLfoSelector08 = partial.tvaLfoSelector48;
  inputs.tvaLfoState318 = aggregate.tvaLfo;
  inputs.tvaLfoPartial40 = 0.007874016F; // DAT_001A01F4 (1/127)
  inputs.tvaLfoGlobal3a578 = inputs.tvaBaseGlobal3a578;
  const auto outputs = vsc32NativeDrumCallbackLanes(inputs);

  // These are the direct runtime slots written by the recovered callback
  // writers.  Keep their owner offsets visible in the native state mapping.
  voice.pitchRuntimeCents = outputs.runtime70;
  voice.pitchLfoDepthCents = outputs.runtime6C;
  voice.lfoPhaseDenominator = std::max<std::uint16_t>(1U, outputs.runtimeC2);
  voice.tvfBaseCutoffDomain = outputs.runtimeB0;
  voice.tvfLfoDepth = outputs.runtimeAC;
  auto tvaState = voice.tva.snapshot();
  tvaState.parameters.baseGain = outputs.runtime40;
  // B1BD5 multiplies the current B199D output by the callback-produced
  // +0x3c depth and +0x40 gain lanes.  The frame LFO value is supplied by
  // setLfoScale() immediately before the TVA step; it is not the +0x3c lane.
  tvaState.parameters.lfoDepth = outputs.runtime3C;
  voice.tva.restore(tvaState);
  return true;
}

void Vsc32DryEngine::configureVoicePitchEnvelope(
    Voice& voice,
    const Vsc32DefinitionTopology::ToneRecord::Partial& partial,
    const std::uint8_t nativeKeyByte,
    const std::uint8_t velocityParameter) noexcept {
  voice.pitchEnvelopeLevels.fill(0.0F);
  voice.pitchEnvelopeDurations.fill(0U);
  voice.pitchEnvelopeSteps.fill(0.0F);
  voice.pitchEnvelopeStage = 0U;
  voice.pitchEnvelopeTick = 0U;
  voice.pitchEnvelopeEnabled = false;
  voice.pitchEnvelopeCents = 0.0F;

  // The owner has two independent prerequisites here: the DAT_001A1B60
  // tone-scale row for FUN_001ADA26 and the two pointer-selected maps for
  // FUN_001AD93F. Keep the whole join fail-closed if either evidence family
  // is absent; a partial envelope is less faithful than an explicit zero.
  if (voice.bank == nullptr || !voice.bank->pitchEnvelopeScaleTablePresent ||
      !voice.bank->pitchDurationMapsPresent)
    return;
  const auto toneScale = voice.bank->pitchEnvelopeScaleTable[
      partial.pitchEnvelopeToneScaleSelector & 0x7fU];
  const Vsc32NativePitchEnvelopeLevelInputs levelInputs{
      toneScale, partial.pitchEnvelopeLevelSources, velocityParameter,
      partial.pitchEnvelopeSource18, 0.0015625000232830644F, 0.015625F, 1.0F};
  voice.pitchEnvelopeLevels = vsc32NativePitchEnvelopeLevels(levelInputs);

  const auto& tables = vsc32NativeLookupTables();
  const auto mapBytes = Vsc32PreparedBank::pitchDurationMapEntryCount;
  const auto mapAOffset = static_cast<std::size_t>(
      partial.pitchDurationMapSelector & 0x7fU) * mapBytes;
  const auto mapBOffset = static_cast<std::size_t>(
      partial.pitchDurationTerminalMapSelector & 0x7fU) * mapBytes;
  if (mapAOffset + mapBytes > voice.bank->pitchDurationMapA.size() ||
      mapBOffset + mapBytes > voice.bank->pitchDurationMapB.size())
    return;
  const auto mapA = std::span<const std::uint8_t>(
      voice.bank->pitchDurationMapA.data() + mapAOffset, mapBytes);
  const auto mapB = std::span<const std::uint8_t>(
      voice.bank->pitchDurationMapB.data() + mapBOffset, mapBytes);
  for (std::size_t index = 0U; index < 4U; ++index) {
    const auto lookup = vsc32NativeA7260Duration(
        partial.pitchDurationSources[index] & 0x7fU, nativeKeyByte, mapA,
        partial.pitchDurationMapKeyFollow, tables.tvaIndex,
        tables.tvaDurationCurve);
    voice.pitchEnvelopeDurations[index] = vsc32NativeTvaTimePostprocess(
        static_cast<std::uint16_t>(lookup & 0xffffU), velocityParameter,
        partial.pitchDurationPostprocessSource);
  }
  const auto terminalLookup = vsc32NativeA7260Duration(
      partial.pitchDurationSources[4U] & 0x7fU, nativeKeyByte, mapB,
      partial.pitchDurationTerminalKeyFollow, tables.tvaIndex,
      tables.tvaDurationCurve);
  voice.pitchEnvelopeDurations[4U] = vsc32NativeTvaTimePostprocess(
      static_cast<std::uint16_t>(terminalLookup & 0xffffU), velocityParameter,
      partial.pitchDurationPostprocessSource);

  // ADB90 initializes the consumer at the first target. B1E79 then advances
  // toward the next target using four runtime stage deltas; the fifth stage
  // snaps to the zero target and marks the pitch envelope complete.
  voice.pitchEnvelopeCents = voice.pitchEnvelopeLevels[0U];
  for (std::size_t index = 0U; index < 4U; ++index) {
    const auto duration = static_cast<float>(voice.pitchEnvelopeDurations[index]);
    voice.pitchEnvelopeSteps[index] = duration == 0.0F
        ? 0.0F
        : (voice.pitchEnvelopeLevels[index + 1U] -
           voice.pitchEnvelopeLevels[index]) / duration;
  }
  voice.pitchEnvelopeEnabled = true;
}

void Vsc32DryEngine::advanceVoicePitchEnvelope(Voice& voice) noexcept {
  if (!voice.active || !voice.pitchEnvelopeEnabled) return;
  const auto stage = static_cast<std::size_t>(voice.pitchEnvelopeStage);
  if (stage >= voice.pitchEnvelopeDurations.size()) {
    voice.pitchEnvelopeCents = 0.0F;
    voice.pitchEnvelopeEnabled = false;
    return;
  }
  if (voice.pitchEnvelopeTick == voice.pitchEnvelopeDurations[stage]) {
    voice.pitchEnvelopeTick = 0U;
    voice.pitchEnvelopeStage = static_cast<std::uint8_t>(stage + 1U);
    if (stage >= 3U) {
      // FUN_001B1E79's stage-four branch stores parameter +0x64, which
      // ADB90 explicitly zeroes, and raises the completion flag.
      voice.pitchEnvelopeCents = 0.0F;
      voice.pitchEnvelopeEnabled = false;
      return;
    }
    voice.pitchEnvelopeCents = voice.pitchEnvelopeLevels[stage + 1U];
    return;
  }
  voice.pitchEnvelopeCents += voice.pitchEnvelopeSteps[stage];
  ++voice.pitchEnvelopeTick;
}

float Vsc32DryEngine::sampleAt(const Voice& voice) const noexcept {
  if (!voice.active || voice.bank == nullptr ||
      voice.sampleIndex >= voice.bank->topology.samples.size()) return 0.0F;
  const auto& descriptor = voice.bank->topology.samples[voice.sampleIndex];
  if (descriptor.sampleLength == 0U ||
      static_cast<std::uint64_t>(descriptor.pcmOffset) + descriptor.sampleLength >
        voice.bank->pcm.size()) return 0.0F;
  const auto interpolated = vsc32NativeD4E10SampleAt(
      std::span<const std::int8_t>(voice.bank->pcm).subspan(descriptor.pcmOffset,
                                                              descriptor.sampleLength),
      descriptor.sampleLength, descriptor.loopLength, descriptor.loopMode,
      voice.nativePhaseQ15);
  return interpolated;
}

void Vsc32DryEngine::advance(Voice& voice) noexcept {
  if (!voice.active || voice.bank == nullptr ||
      voice.sampleIndex >= voice.bank->topology.samples.size()) {
    voice.active = false;
    return;
  }
  const auto& descriptor = voice.bank->topology.samples[voice.sampleIndex];
  const auto geometry = vsc32NativePhaseGeometry(
      descriptor.sampleLength, descriptor.loopLength);
  // The owner always advances the packed cursor and subtracts one loop
  // delta past BC<<15-1. Degenerate/inspection fixtures retain the bounded
  // historical fallback below, never a zero-loop native geometry.
  if (geometry.has_value() && descriptor.loopLength > 0U) {
    voice.nativePhaseQ15 = static_cast<std::uint32_t>(vsc32NativePhaseAdvance(
        static_cast<std::int32_t>(voice.nativePhaseQ15),
        static_cast<std::int32_t>(voice.nativeIncrementQ15), *geometry));
    voice.phase = static_cast<double>(voice.nativePhaseQ15) / 32768.0;
    return;
  }
  const auto length = static_cast<double>(descriptor.sampleLength);
  const auto loopLength = static_cast<double>(descriptor.loopLength);
  voice.nativePhaseQ15 += voice.nativeIncrementQ15;
  voice.phase = static_cast<double>(voice.nativePhaseQ15) / 32768.0;
  // The mapped VSC descriptor uses mode 0 for forward looping and mode 2 for
  // terminal one-shot playback. Other values remain conservative one-shots.
  if (descriptor.loopMode == 0U && loopLength > 0.0 && voice.phase >= length) {
    const auto loopLengthQ15 = static_cast<std::uint64_t>(descriptor.loopLength) << 15U;
    const auto loopEndQ15 = static_cast<std::uint64_t>(descriptor.sampleLength) << 15U;
    const auto loopStartQ15 = loopEndQ15 - loopLengthQ15;
    if (loopLengthQ15 != 0U)
      voice.nativePhaseQ15 = loopStartQ15 +
          ((voice.nativePhaseQ15 - loopEndQ15) % loopLengthQ15);
    voice.phase = static_cast<double>(voice.nativePhaseQ15) / 32768.0;
  } else if (voice.phase >= length) {
    voice.active = false;
  }
}

void Vsc32DryEngine::releaseNote(const std::uint8_t channel,
                                 const std::uint8_t note) noexcept {
  // A59C0 consumes a killed/stolen key's pending noteoff before searching
  // surviving key-down voices. CC121 does not clear this per-key ledger.
  if (noteOffDebt_[channel][note] != 0U) {
    --noteOffDebt_[channel][note];
    return;
  }
  Voice* selected = nullptr;
  std::uint64_t oldest = std::numeric_limits<std::uint64_t>::max();
  for (auto& voice : voices_)
    if (voice.active && voice.channel == channel && voice.note == note &&
        !voice.keyReleased && voice.listOrder < oldest) {
      oldest = voice.listOrder;
      selected = &voice;
    }
  if (selected != nullptr) releaseVoiceGroup(*selected);
}

void Vsc32DryEngine::transitionVoiceRelease(Voice& voice) noexcept {
  voice.keyReleased = true;
  voice.sustained = sustain_[voice.channel] || voice.sostenutoHeld;
  voice.listOrder = nextListOrder_++;
  // A5A82 clears each transitioned record's +40 link (1A5BB2..1A5BBE).
  // Admission's unique record order is also a pointer-free detached identity.
  voice.groupId = voice.startOrder;
  if (!voice.sustained) beginRelease(voice);
}

void Vsc32DryEngine::releaseVoiceGroup(Voice& first) noexcept {
  Voice* partner = nullptr;
  for (auto& voice : voices_)
    if (&voice != &first && voice.active && voice.groupId == first.groupId) {
      partner = &voice;
      break;
    }
  // A5A82 moves the selected record first, then its old linked partner.
  // Capture the link before assigning the detached identities.
  transitionVoiceRelease(first);
  if (partner != nullptr) transitionVoiceRelease(*partner);
}

void Vsc32DryEngine::killVoiceGroup(const std::uint64_t group) noexcept {
  for (auto& voice : voices_)
    if (voice.active && voice.groupId == group) voice.active = false;
}

void Vsc32DryEngine::releaseHeldVoices(const std::uint8_t part) noexcept {
  // A5C7A/A690C walk held NEXT links. Moving a newer held entry first
  // reverses that order in the released list; array/admission order cannot
  // substitute for this transition history. Released tails are not recaptured
  // by a later pedal-on (A5C6B only raises the part's hold switch).
  for (;;) {
    Voice* newest = nullptr;
    for (auto& voice : voices_)
      if (voice.active && voice.channel == part && voice.keyReleased &&
          voice.sustained && !sustain_[part] && !voice.sostenutoHeld &&
          (newest == nullptr || voice.listOrder > newest->listOrder))
        newest = &voice;
    if (newest == nullptr) break;
    transitionVoiceRelease(*newest);
  }
}

void Vsc32DryEngine::beginRelease(Voice& voice) noexcept {
  if (voice.active) {
    voice.tva.beginRelease();
    if (voice.tvfEnvelopeEnabled)
      vsc32NativeTvfEnvelopeBeginRelease(voice.tvfEnvelopeState);
  }
}

bool Vsc32DryEngine::applyEvent(const RenderEvent& event) noexcept {
  if (event.type == EventType::midi1) {
    if (event.midiSize < 2U || event.midiSize > 3U ||
        event.midi[0] < 0x80U || event.midi[0] >= 0xf0U)
      return false;
    const auto command = event.midi[0] & 0xf0U;
    if (((command == 0xc0U || command == 0xd0U) && event.midiSize != 2U) ||
        ((command != 0xc0U && command != 0xd0U) && event.midiSize != 3U))
      return false;
    for (std::uint8_t byte = 1U; byte < event.midiSize; ++byte)
      if (event.midi[byte] >= 128U) return false;
  }
  const auto oldGlobalKeyShift = state_.module(0U).global.masterKeyShift;
  const auto oldGlobalPan = state_.module(0U).global.masterPan;
  std::array<MidiChannelState, 16U> oldParts{};
  std::array<bool, 16U> rejectedProgramChanges{};
  for (std::uint8_t part = 0U; part < 16U; ++part)
    oldParts[part] = state_.part(0U, part);

  // A9FB1 stages selection and LSB once per INPUT channel, even when no
  // part receives that channel or all receive gates are closed. RPN and
  // NRPN byte pairs address the same word; CC38 does not execute a producer.
  if (event.type == EventType::midi1 && (event.midi[0] & 0xf0U) == 0xb0U) {
    const auto inputChannel = event.midi[0] & 0x0fU;
    const auto controller = event.midi[1];
    const auto value = event.midi[2];
    auto& ingress = channelIngress_[inputChannel];
    if (controller == 98U || controller == 100U)
      ingress.parameterSelect = static_cast<std::uint16_t>(
          (ingress.parameterSelect & 0x3f80U) | value);
    else if (controller == 99U || controller == 101U)
      ingress.parameterSelect = static_cast<std::uint16_t>(
          (ingress.parameterSelect & 0x007fU) |
          (static_cast<std::uint16_t>(value) << 7U));
    else if (controller == 38U)
      ingress.dataEntryLsb = value;
    else if (controller == 6U) {
      ingress.dataEntryMsb = value;
      ingress.dataEntry = static_cast<std::uint16_t>(
          (static_cast<std::uint16_t>(value) << 7U) | ingress.dataEntryLsb);
      // Adapt the shared reducer's separate RPN/NRPN caches only at the
      // selected producer boundary. The immutable input-channel word is
      // authoritative; a mixed 99/100 or 101/98 pair remains meaningful.
      auto snapshot = state_.snapshot();
      for (std::uint8_t part = 0U; part < 16U; ++part) {
        if (state_.system().channelMessageRxPort[part] != 0U ||
            oldParts[part].receiveChannel != inputChannel) continue;
        auto& target = snapshot.parts[part];
        target.dataEntryLsb = ingress.dataEntryLsb;
        target.rpnMsb = target.nrpnMsb = static_cast<std::uint8_t>(
            ingress.parameterSelect >> 7U);
        target.rpnLsb = target.nrpnLsb = static_cast<std::uint8_t>(
            ingress.parameterSelect & 0x7fU);
        target.parameterSelect = ingress.parameterSelect == 0x3fffU
            ? GsParameterSelect::none : ingress.parameterSelect <= 2U
            ? GsParameterSelect::rpn : GsParameterSelect::nrpn;
      }
      state_.restore(snapshot);
    } else if (controller == 121U) {
      ingress.parameterSelect = 0x3fffU;
    }
  }
  bool nativeUniversalCoarse = false;
  if (event.type == EventType::sysex) {
    auto body = event.sysex;
    bool validFraming = true;
    if (!body.empty() && body.front() == 0xf0U) {
      validFraming = body.size() >= 3U && body.back() == 0xf7U;
      if (validFraming) body = body.subspan(1U, body.size() - 2U);
    } else if (!body.empty() && body.back() == 0xf7U) {
      body = body.first(body.size() - 1U);
    }
    nativeUniversalCoarse = validFraming && body.size() == 6U &&
        (body[0U] == 0x7eU || body[0U] == 0x7fU) && body[2U] == 4U &&
        body[3U] == 4U && std::all_of(body.begin(), body.end(),
                                    [](auto byte) { return byte < 128U; });
  }
  // The shared GS reducer does not model VSC's nonstandard Universal Coarse
  // lane; validate/admit it here rather than misclassifying it as short DT1.
  const auto stateResult = nativeUniversalCoarse ? MidiApplyResult::changed
                                               : state_.applyEvent(0U, event);
  if (stateResult == MidiApplyResult::invalid) return false;
  if (stateResult == MidiApplyResult::reset) {
    for (auto& voice : voices_) voice = {};
    sustain_.fill(false);
    sostenuto_.fill(false);
    voiceReserve_ = kNativeVoiceReserve;
    controlFrame_ = 0U;
    globalFineTuneCents_ = 0.0F;
    globalCoarseTuneCents_ = 0.0F;
    selectedDrumKits_.fill(0U);
    for (auto& debt : noteOffDebt_) debt.fill(0U);
    polyphonic_.fill(true);
    lastPortamentoNote_.fill(0xffU);
    // A76BD restores part defaults, but unlike cold A9799 it leaves the
    // input-channel selector and pending Data Entry history untouched.
    for (std::uint8_t part = 0U; part < 16U; ++part) {
      auto& controller = controllers_[part];
      vsc32ResetControllerState(controller);
      const auto inputChannel = state_.part(0U, part).receiveChannel;
      if (inputChannel < channelIngress_.size()) {
        const auto& ingress = channelIngress_[inputChannel];
        controller.parameterSelect = ingress.parameterSelect;
        controller.dataEntry = ingress.dataEntry;
        controller.dataEntryMsb = ingress.dataEntryMsb;
        controller.dataEntryLsb = ingress.dataEntryLsb;
      }
      nativeParameterSelect_[part] = controller.parameterSelect;
    }
    for (auto& map : nativeKeyMap_)
      for (std::size_t note = 0U; note < map.size(); ++note)
        map[note] = static_cast<std::uint8_t>(note);
    if (effects_ != nullptr) effects_->reset();
    return true;
  }
  if (event.type == EventType::midi1 && (event.midi[0] & 0xf0U) == 0xc0U) {
    // AB0F9 validates before committing selected bank/program/tone. CC0's
    // pending bank (+34) is separate and survives an invalid Program Change.
    // Correct only selected state after the generic reducer, leaving the
    // staging lane and existing voices untouched (1AB339..1AB35F).
    const auto inputChannel = event.midi[0] & 0x0fU;
    auto snapshot = state_.snapshot();
    bool adapted = false;
    for (std::uint8_t part = 0U; part < 16U; ++part) {
      if (state_.system().channelMessageRxPort[part] != 0U ||
          oldParts[part].receiveChannel != inputChannel ||
          !oldParts[part].receiveProgramChange) continue;
      auto& target = snapshot.parts[part];
      const auto* bank = selectBank(target);
      if (bank == nullptr) continue;
      bool supported = true;
      if (target.drumPart() && bank->topology.drumProgramTablePresent) {
        supported = bank->topology.drumProgramKitIndices[target.tone.program] <
                    bank->topology.drumKits.size();
      } else if (!target.drumPart() && bank->topology.variationTablePresent) {
        // AAEAF checks Program Rx, not Bank Rx: ACA24 gates only CC0's
        // staging write. A bank staged before Bank Rx was disabled remains
        // the requested bank for subsequent Program Changes.
        const std::array coordinate{oldParts[part].bankMsb, event.midi[1U]};
        adapted = adapted || target.tone.bankMsb != coordinate[0U];
        target.tone.bankMsb = coordinate[0U];
        const auto tone = bank->topology.variationToneIndices[
            static_cast<std::size_t>(coordinate[0U]) * 128U + coordinate[1U]];
        supported = std::find(kNativeGsToneDenials.begin(),
            kNativeGsToneDenials.end(), coordinate) == kNativeGsToneDenials.end() &&
            tone < 1500U && tone < bank->topology.tones.size();
      }
      if (!supported) {
        target.tone = oldParts[part].tone;
        target.toneMapNumber = oldParts[part].toneMapNumber;
        rejectedProgramChanges[part] = true;
        adapted = true;
      }
    }
    if (adapted) state_.restore(snapshot);
  }
  if (event.type == EventType::midi1 &&
      ((event.midi[0] & 0xf0U) == 0xb0U || (event.midi[0] & 0xf0U) == 0xe0U)) {
    const auto command = event.midi[0] & 0xf0U;
    const auto inputChannel = event.midi[0] & 0x0fU;
    const auto controller = event.midi[1];
    const auto& ingress = channelIngress_[inputChannel];
    auto snapshot = state_.snapshot();
    for (std::uint8_t part = 0U; part < 16U; ++part) {
      if (state_.system().channelMessageRxPort[part] != 0U ||
          oldParts[part].receiveChannel != inputChannel) continue;
      auto& target = snapshot.parts[part];
      const auto& native = controllers_[part];
      if (command == 0xe0U) {
        if (!native.receivePitchBend) target.pitchBend = oldParts[part].pitchBend;
        continue;
      }
      if (controller == 32U)
        target.bankLsb = oldParts[part].bankLsb; // native Bank LSB is a no-op
      else if (controller == 1U && !native.receiveModulation)
        target.modulation = oldParts[part].modulation;
      else if (controller == 38U)
        target.masterFineTune = oldParts[part].masterFineTune; // stage only
      else if (controller == 6U) {
        // AB7AA / ABF2A / ABFBD share the CC and RPN receive gates. The
        // shared reducer has no receive-RPN lane, so restore those outputs
        // before the live callback observes them when native admission fails.
        if (!target.receiveControlChange || !native.receiveRpn) {
          target.pitchBendSensitivity = oldParts[part].pitchBendSensitivity;
          target.masterFineTune = oldParts[part].masterFineTune;
          target.masterCoarseTune = oldParts[part].masterCoarseTune;
        } else if (ingress.parameterSelect == 0U) {
          target.pitchBendSensitivity = std::min<std::uint8_t>(
              ingress.dataEntryMsb, 24U);
        } else if (ingress.parameterSelect == 1U) {
          target.masterFineTune = ingress.dataEntry;
        } else if (ingress.parameterSelect == 2U) {
          target.masterCoarseTune = std::clamp<std::uint8_t>(
              ingress.dataEntryMsb, 40U, 88U);
        }
      } else if (controller == 121U) {
        // A7646 calls these writers ungated. CC5/CC84 and pending entry
        // bytes survive; the generic GM reset helper must not erase them.
        target.modulation = 0U;
        target.pitchBend = 8192U;
        target.expression = 127U;
        target.portamentoSwitch = false;
        target.portamentoTime = oldParts[part].portamentoTime;
        target.portamentoControl = oldParts[part].portamentoControl;
      }
      if (controller == 6U || controller == 38U || controller == 98U ||
          controller == 99U || controller == 100U || controller == 101U ||
          controller == 121U) {
        target.dataEntryMsb = ingress.dataEntryMsb;
        target.dataEntryLsb = ingress.dataEntryLsb;
        target.rpnMsb = target.nrpnMsb = static_cast<std::uint8_t>(
            ingress.parameterSelect >> 7U);
        target.rpnLsb = target.nrpnLsb = static_cast<std::uint8_t>(
            ingress.parameterSelect & 0x7fU);
        target.parameterSelect = ingress.parameterSelect == 0x3fffU
            ? GsParameterSelect::none : ingress.parameterSelect <= 2U
            ? GsParameterSelect::rpn : GsParameterSelect::nrpn;
      }
    }
    state_.restore(snapshot);
  }
  // AD7B0 is a static producer, not an every-quantum scale-tuning reader.
  // Scale-row writes alone affect new admissions; key/coarse writers rebuild
  // the static base of active voices with the then-current row.
  for (auto& voice : voices_)
    if (voice.active && (oldGlobalKeyShift != state_.module(0U).global.masterKeyShift ||
        oldParts[voice.channel].masterCoarseTune != state_.part(0U, voice.channel).masterCoarseTune ||
        oldParts[voice.channel].keyShift != state_.part(0U, voice.channel).keyShift))
      refreshStaticPitch(voice);
  if (event.type == EventType::sysex) {
    const auto decoded = decodeRolandGsDt1(event.sysex);
    if (decoded.ok()) {
      auto address = decoded.message.address;
      for (const auto value : decoded.message.data) {
        if (address.high == 0x40U && address.middle == 0x00U &&
            address.low == 6U && value == 0U) {
          // A7E32 explicitly ignores zero; it is not hard-left master pan.
          auto snapshot = state_.snapshot();
          snapshot.modules[0U].global.masterPan = oldGlobalPan;
          state_.restore(snapshot);
        }
        if (address.high == 0x40U && address.middle == 0x00U && address.low < 4U)
          globalFineTuneCents_ = vsc32NativeGsMasterTuneCents(
              state_.module(0U).global.masterTune);
        if (address.high == 0x40U && address.middle == 0x01U &&
            address.low >= 0x10U && address.low < 0x20U)
          voiceReserve_[address.low - 0x10U] = value;
        if (address.high == 0x40U &&
            ((address.middle & 0xf0U) == 0x10U ||
             (address.middle & 0xf0U) == 0x20U)) {
          // GS block0 is physical part10, blocks1..9 are parts1..9.
          // This routing is independent of the current MIDI receive channel.
          const auto block = static_cast<std::uint8_t>(address.middle & 0x0fU);
          const auto part = static_cast<std::uint8_t>(
              block == 0U ? 9U : block <= 9U ? block - 1U : block);
          (void)vsc32ApplyControllerGs(controllers_[part], address.middle,
                                      address.low, value);
          if ((address.middle & 0xf0U) == 0x10U &&
              (address.low == 0x1fU || address.low == 0x20U)) {
            auto snapshot = state_.snapshot();
            snapshot.parts[part].cc1Controller = controllers_[part].customCcNumbers[0U];
            snapshot.parts[part].cc2Controller = controllers_[part].customCcNumbers[1U];
            state_.restore(snapshot);
          }
        }
        address = incrementGsAddress(address);
      }
    }
    auto body = event.sysex;
    if (!body.empty() && body.front() == 0xf0U) body = body.subspan(1U);
    if (!body.empty() && body.back() == 0xf7U) body = body.first(body.size() - 1U);
    if (body.size() == 6U && (body[0U] == 0x7eU || body[0U] == 0x7fU) &&
        body[2U] == 4U) {
      if (body[3U] == 3U)
        globalFineTuneCents_ = vsc32NativeFineTuneCents(
            state_.module(0U).global.universalFineTune);
      else if (body[3U] == 4U && body[4U] < 128U && body[5U] < 128U)
        globalCoarseTuneCents_ = vsc32NativeCoarseTuneCents(body[4U]);
    }
    for (std::uint8_t part = 0U; part < 16U; ++part) refreshPitch(part);
    return true;
  }
  if (event.type != EventType::midi1 || event.midiSize == 0U) return true;
  const auto inputChannel = static_cast<std::uint8_t>(event.midi[0] & 0x0fU);
  for (std::uint8_t part = 0U; part < 16U; ++part)
    if (!rejectedProgramChanges[part] &&
        state_.system().channelMessageRxPort[part] == 0U &&
        state_.part(0U, part).receiveChannel == inputChannel &&
        !applyPartEvent(event, part)) return false;
  return true;
}

bool Vsc32DryEngine::applyPartEvent(
    const RenderEvent& event, const std::uint8_t channel) noexcept {
  const auto status = event.midi[0];
  if (status < 0x80U || status >= 0xf0U) return true;
  const auto command = static_cast<std::uint8_t>(status & 0xf0U);
  const auto data1 = event.midiSize > 1U ? event.midi[1] : 0U;
  const auto data2 = event.midiSize > 2U ? event.midi[2] : 0U;
  const auto part = state_.part(0U, channel);
  auto& controller = controllers_[channel];
  controller.receiveControlChange = part.receiveControlChange;
  const auto& ingress = channelIngress_[status & 0x0fU];
  controller.parameterSelect = ingress.parameterSelect;
  controller.dataEntry = ingress.dataEntry;
  controller.dataEntryMsb = ingress.dataEntryMsb;
  controller.dataEntryLsb = ingress.dataEntryLsb;
  // The custom CC producers run before the standard command, including
  // collisions with CC7 and the nominally ignored native Bank LSB.
  (void)vsc32ApplyControllerMidi(controller, status,
      static_cast<std::uint8_t>(data1), static_cast<std::uint8_t>(data2));
  nativeParameterSelect_[channel] = controller.parameterSelect;
  const auto* selectedBank = selectBank(part);
  if (command == 0xc0U) {
    if (!part.receiveProgramChange) return true;
    if (part.drumPart() && selectedBank != nullptr &&
        selectedBank->topology.drumProgramTablePresent) {
      const auto kit = selectedBank->topology.drumProgramKitIndices[part.tone.program];
      if (kit < selectedBank->topology.drumKits.size()) {
        const auto map = std::min<std::uint8_t>(part.rhythmMap, 2U) - 1U;
        selectedDrumKits_[map] = kit;
        auto snapshot = state_.snapshot();
        snapshot.modules[0U].drumMaps[map] = {};
        state_.restore(snapshot);
      }
    }
    refreshPitch(channel);
  } else if (command == 0xb0U) {
    // Channel-mode commands bypass ordinary CC reception in A9FB1.
    if (!part.receiveControlChange && data1 < 120U) return true;
    // A9FB1 selects the private 0x0c00 parameter through NRPN MSB/LSB
    // (controllers 99/98), then A8CF applies a signed seven-bit Data Entry
    // delta to map +0x180 + note.  Keep the reducer explicit and bounded so
    // the voice admission path consumes the same mutable key byte as ADB90.
    if (data1 == 6U && part.receiveNrpn &&
               (nativeParameterSelect_[channel] & 0x3f80U) == 0x0c00U) {
      const auto noteIndex = static_cast<std::uint8_t>(
          nativeParameterSelect_[channel] & 0x7fU);
      const auto delta = static_cast<int>(data2) - 0x40;
      if (part.drumPart() && selectedBank != nullptr) {
        const auto map = std::min<std::uint8_t>(part.rhythmMap, 2U) - 1U;
        const auto kit = selectedDrumKits_[map];
        const auto base = selectedBank->drumDefinitionsOwnerDerived &&
                kit < selectedBank->topology.drumKits.size()
            ? selectedBank->topology.drumKits[kit].keys[noteIndex].playNote
            : selectedBank->drumDefinitions[map * 128U + noteIndex].playNote;
        auto snapshot = state_.snapshot();
        auto& key = snapshot.modules[0U].drumMaps[map].keys[noteIndex];
        key.playNote = static_cast<std::uint8_t>(std::clamp(
            static_cast<int>(base) + delta, 0, 127));
        key.pitchCoarse = 0;
        key.overrideMask = static_cast<std::uint16_t>(
            (key.overrideMask | (1U << 1U)) & ~(1U << 10U));
        state_.restore(snapshot);
      }
    }
    if (data1 == 64U) {
      sustain_[channel] = data2 >= 64U;
      releaseHeldVoices(channel);
    } else if (data1 == 66U) {
      const auto wasHeld = sostenuto_[channel];
      sostenuto_[channel] = data2 >= 64U;
      if (sostenuto_[channel] && !wasHeld)
        for (auto& voice : voices_)
          if (voice.active && voice.channel == channel && !voice.keyReleased)
            voice.sostenutoHeld = true;
      if (!sostenuto_[channel]) {
        for (auto& voice : voices_)
          if (voice.active && voice.channel == channel)
            voice.sostenutoHeld = false;
        releaseHeldVoices(channel);
      }
    } else if (data1 == 5U) {
      // FUN_001A9FB1 -> FUN_001AC279 copies CC#5 into the active voice
      // selector at owner offset +0x1A4. Keep that write explicit on every
      // admitted native voice; the channel reducer also preserves it for
      // the next note admission.
      for (auto& voice : voices_)
        if (voice.active && voice.channel == channel)
          voice.portamentoSelector = static_cast<std::uint8_t>(data2 & 0x7fU);
    } else if (data1 == 65U) {
      for (auto& voice : voices_)
        if (voice.active && voice.channel == channel)
          voice.portamentoEnabled = data2 >= 64U;
    } else if (data1 == 84U) {
      for (auto& voice : voices_)
        if (voice.active && voice.channel == channel)
          voice.portamentoSource = static_cast<std::uint8_t>(data2 & 0x7fU);
    } else if (data1 == 120U) {
      noteOffDebt_[channel].fill(0U);
      for (auto& voice : voices_)
        if (voice.active && voice.channel == channel) voice.active = false;
    } else if (data1 == 126U || data1 == 127U) {
      // These call all-sounds-off before selecting mono/poly, not note-off.
      noteOffDebt_[channel].fill(0U);
      polyphonic_[channel] = data1 == 127U;
      for (auto& voice : voices_)
        if (voice.active && voice.channel == channel) voice.active = false;
    } else if (data1 >= 123U && data1 <= 125U) {
      const auto occupied = std::any_of(voices_.begin(), voices_.end(),
          [channel](const Voice& voice) { return voice.active && voice.channel == channel; });
      if (occupied) noteOffDebt_[channel].fill(0U);
      // A5DF1 visits key-down NEXT (newest), moving each linked chain in
      // that order. Destination PREV chronology reflects those transitions.
      for (;;) {
        Voice* newest = nullptr;
        for (auto& voice : voices_)
          if (voice.active && voice.channel == channel && !voice.keyReleased &&
              (newest == nullptr || voice.listOrder > newest->listOrder)) newest = &voice;
        if (newest == nullptr) break;
        releaseVoiceGroup(*newest);
      }
    } else if (data1 == 121U) {
      sustain_[channel] = false;
      sostenuto_[channel] = false;
      for (auto& voice : voices_)
        if (voice.channel == channel) {
          voice.sostenutoHeld = false;
          voice.portamentoEnabled = false;
        }
      releaseHeldVoices(channel);
    }
    refreshPitch(channel);
    return true;
  }
  if (command == 0xe0U || command == 0xd0U) {
    refreshPitch(channel);
    return true;
  }
  if (command == 0x80U || (command == 0x90U && data2 == 0U)) {
    if (!part.receiveNotes) return true;
    if (part.drumPart()) {
      const auto map = std::min<std::uint8_t>(part.rhythmMap, 2U) - 1U;
      const auto storedKey = state_.module(0U).drumMaps[map].keys[data1 & 0x7fU];
      const auto drumKey = resolveDrumKey(
          selectedBank, map, data1 & 0x7fU, storedKey, selectedDrumKits_[map]);
      if (!drumKey.receiveNoteOff)
        return true;
    }
    releaseNote(channel, data1 & 0x7fU);
    return true;
  }
  if (command != 0x90U || data2 == 0U) return true;
  if (!part.receiveNotes || data1 >= 128U ||
      data1 < part.keyboardRangeLow || data1 > part.keyboardRangeHigh) return true;
  const auto* bank = selectedBank;
  if (bank == nullptr) return true;
  const auto note = static_cast<std::uint8_t>(data1 & 0x7fU);
  // A4F80 consumes the one-shot +1A5 source before the drum receive-note
  // gate, choke/assign handling and raw-velocity partial admission checks.
  const bool sourceOverride = part.portamentoControl != 0xffU;
  const auto sourceNote = sourceOverride
      ? part.portamentoControl
      : (part.portamentoSwitch ? lastPortamentoNote_[channel] : 0xffU);
  if (sourceOverride) {
    auto snapshot = state_.snapshot();
    snapshot.parts[channel].portamentoControl = 0xffU;
    state_.restore(snapshot);
  }
  const GsDrumKeyState* drumKey = nullptr;
  GsDrumKeyState resolvedDrumKey{};
  std::uint8_t mappedNote = note;
  if (part.drumPart()) {
    // Do not turn ADEL's generic reset values into a claimed VSC drum bank.
    // The immutable owner definition table is required for percussion note
    // admission; explicit GS overrides are layered on top of it below.
    if (!bank->drumDefinitionsPresent) return true;
    const auto map = std::min<std::uint8_t>(part.rhythmMap, 2U) - 1U;
    resolvedDrumKey = resolveDrumKey(
        bank, map, note, state_.module(0U).drumMaps[map].keys[note], selectedDrumKits_[map]);
    drumKey = &resolvedDrumKey;
    if (!drumKey->receiveNoteOn) return true;
    mappedNote = static_cast<std::uint8_t>(drumKey->playNote & 0x7fU);
  }
  // ADB90 rewrites parameter +0x11 before fanning out to TVA/TVF producers.
  // Keep this transformed byte distinct from the raw MIDI velocity used for
  // ingress diagnostics and drum admission.
  const auto velocityParameter = vsc32NativeVelocityParameter(
      static_cast<std::uint8_t>(data2 & 0x7fU), part.velocitySenseDepth,
      part.velocitySenseOffset);
  const auto binding = bindingIndex(part.tone.program, mappedNote, part.tone.bankMsb);
  // PreparedModel owns the binding vectors. A caller-supplied reduced model
  // is still a valid object, but it must fail closed instead of allowing an
  // audio-thread out-of-bounds read when it has not run preparation.
  if (binding >= bank->voiceSampleIndices.size() ||
      binding >= bank->voiceSecondarySampleIndices.size() ||
      binding >= bank->voiceToneIndices.size())
    return true;
  auto toneIndex = bank->voiceToneIndices[binding];
  if (drumKey != nullptr && bank->topology.drumProgramTablePresent) {
    const auto kit = selectedDrumKits_[std::min<std::uint8_t>(part.rhythmMap, 2U) - 1U];
    if (kit >= bank->topology.drumKits.size()) return true;
    toneIndex = bank->topology.drumKits[kit].toneIndices[note];
  }
  if (toneIndex == vsc32MissingSample || toneIndex >= bank->topology.tones.size()) return true;
  const auto& tone = bank->topology.tones[toneIndex];
  const auto zoneKey = static_cast<std::uint8_t>(std::clamp(
      static_cast<int>(mappedNote) + (drumKey == nullptr
          ? std::clamp<int>(part.masterCoarseTune, 40, 88) +
              std::clamp<int>(part.keyShift, 40, 88) +
              std::clamp<int>(state_.module(0U).global.masterKeyShift, 40, 88) - 192
          : 0), 0, 127));
  // Sample-zone admission is a live transformed-key lookup. A cached
  // note/root-key proximity heuristic cannot preserve AB3ED at boundaries.
  const auto sampleIndex = (tone.partialMask & 1U) != 0U
      ? vsc32SelectZoneSample(bank->topology, tone.partials[0], zoneKey)
      : vsc32MissingSample;
  const auto secondarySampleIndex = (tone.partialMask & 2U) != 0U
      ? vsc32SelectZoneSample(bank->topology, tone.partials[1], zoneKey)
      : vsc32MissingSample;
  // A4F80 invokes A5D6D before same-key assignment. Choking a key-down
  // drum first must not manufacture an assign-mode note-off debt afterwards.
  if (drumKey != nullptr && drumKey->assignGroup != 0U) {
    const auto map = std::min<std::uint8_t>(part.rhythmMap, 2U) - 1U;
    for (auto& voice : voices_) {
      if (!voice.active || voice.channel != channel || voice.keyReleased) continue;
      // A5D6D reads CURRENT map[old raw key], not an admitted group cache.
      const auto currentKey = resolveDrumKey(bank, map, voice.note,
          state_.module(0U).drumMaps[map].keys[voice.note], selectedDrumKits_[map]);
      if (currentKey.assignGroup == drumKey->assignGroup)
        voice.active = false; // A5343 removes one record, without note-off debt.
    }
  }
  if (part.assignMode == GsAssignMode::single) {
    Voice* previous = nullptr;
    // A5807 searches key-down, held, then released list NEXT links and
    // kills ONE matching chain, not every same-key admission. NEXT means
    // newest class entry, including held/released transition history.
    for (const int listClass : {2, 1, 0}) {
      for (auto& voice : voices_) {
        const auto candidateClass = voice.keyReleased ? (voice.sustained ? 1 : 0) : 2;
        if (voice.active && voice.channel == channel && voice.note == note &&
            candidateClass == listClass && (previous == nullptr ||
                voice.listOrder > previous->listOrder)) previous = &voice;
      }
      if (previous != nullptr) break;
    }
    if (previous != nullptr) {
      if (polyphonic_[channel] && !previous->keyReleased)
        ++noteOffDebt_[channel][note];
      killVoiceGroup(previous->groupId);
    }
  } else if (part.assignMode == GsAssignMode::limitedMulti) {
    Voice* previous = nullptr;
    for (int listClass = 0; listClass < 3 && previous == nullptr; ++listClass)
      for (auto& voice : voices_) {
        const auto candidateClass = voice.keyReleased ? (voice.sustained ? 1 : 0) : 2;
        if (voice.active && voice.channel == channel && voice.note == note &&
            candidateClass == listClass && (previous == nullptr ||
                voice.listOrder < previous->listOrder)) previous = &voice;
      }
    if (previous != nullptr) {
      if (previous->sameKeyMark) {
        // A528B's param4 key-down branch increments regardless poly mode.
        if (!previous->keyReleased) ++noteOffDebt_[channel][note];
        killVoiceGroup(previous->groupId);
      }
      else previous->sameKeyMark = true;
    }
  }
  const auto group = nextStartOrder_;
  std::size_t protectedVoice = vsc32MaximumVoices;
  const auto startVoice = [&](const std::uint16_t selectedSample,
                              const std::size_t partialIndex) noexcept {
    if (selectedSample == vsc32MissingSample ||
        selectedSample >= bank->topology.samples.size()) return;
    const auto& descriptor = bank->topology.samples[selectedSample];
    if (descriptor.sampleLength == 0U) return;
    const auto& partial = tone.partials[std::min<std::size_t>(partialIndex, tone.partials.size() - 1U)];
    // A4F80 compares RAW MIDI velocity with partial+41/+43 before A5449.
    // ADB90's velocity-sense transform belongs later to gain/envelopes.
    if (data2 < partial.lower || data2 > partial.upper) return;
    auto* allocated = allocateVoice(channel, protectedVoice);
    if (allocated == nullptr) return;
    auto& voice = *allocated;
    protectedVoice = static_cast<std::size_t>(&voice - voices_.data());
    voice = {};
    voice.bank = bank;
    voice.sampleIndex = selectedSample;
    voice.toneIndex = toneIndex;
    voice.partialIndex = static_cast<std::uint8_t>(partialIndex);
    voice.channel = channel;
    voice.note = note;
    voice.pitchedNote = mappedNote;
    voice.drumVoice = drumKey != nullptr;
    voice.startOrder = nextStartOrder_++;
    voice.listOrder = nextListOrder_++;
    voice.groupId = group;
    voice.phase = 0.0;
    refreshStaticPitch(voice);
    auto pitchCents = static_cast<double>(voice.pitchBaseCents);
    if (drumKey != nullptr)
      pitchCents = std::clamp(pitchCents +
          static_cast<double>(drumKey->pitchCoarse) * 100.0, -9600.0, 9600.0);
    voice.pitchBaseCents = static_cast<float>(pitchCents);
    voice.pitchEnvelopeCents = 0.0F;
    voice.pitchPortamentoCents = 0.0F;
    voice.pitchLfoDepthCents = vsc32NativePitchBase(partial.pitchLfoTone0e,
                                                   64U, 0.0F);
    voice.portamentoSelector = part.portamentoTime;
    voice.portamentoSource = sourceNote == 0xffU
        ? 0xffU : static_cast<std::uint8_t>(sourceNote & 0x7fU);
    // CC#84 is the owner's one-shot source-note override (+0x1A5); it
    // activates the same admission ramp even when the persistent CC#65
    // switch lane is low.
    voice.portamentoEnabled = part.portamentoSwitch || sourceOverride;
    voice.portamentoDuration = 0U;
    if (sourceNote != 0xffU && bank->portamentoDurationTablePresent) {
      const Vsc32NativePortamentoDurationInputs durationInputs{
          static_cast<float>(static_cast<int>(sourceNote) -
                             static_cast<int>(mappedNote)) * 100.0F,
          voice.portamentoSelector, 0.0125F, 0.0F};
      if (const auto duration = vsc32NativePortamentoDuration(
              durationInputs, bank->portamentoDurationTable);
          duration.has_value())
        // FUN_001ADB90 stores the producer result through AX into the
        // runtime +0x7C word; retain the same 16-bit wrap at admission.
        voice.portamentoDuration = *duration & 0xffffU;
    }
    const auto initialPortamentoCents =
        sourceNote == 0xffU || voice.portamentoDuration == 0U
            ? 0.0F
            : static_cast<float>(static_cast<int>(sourceNote) -
                                 static_cast<int>(mappedNote)) * 100.0F;
    const auto portamentoRamp = vsc32NativePortamentoRampConfigure(
        initialPortamentoCents, 0.0F, voice.portamentoDuration);
    voice.pitchPortamentoCents = portamentoRamp.currentCents;
    voice.portamentoTargetCents = portamentoRamp.targetCents;
    voice.portamentoStepCents = portamentoRamp.stepCents;
    voice.portamentoTick = portamentoRamp.tick;
    voice.baseIncrement = std::max(
        0.01, kVsc32PcmRate / sampleRate_ * std::exp2(pitchCents / 1200.0));
    voice.increment = voice.baseIncrement;
    voice.nativePhaseQ15 = 0U;
    const auto phaseGeometry = vsc32NativePhaseGeometry(
        descriptor.sampleLength, descriptor.loopLength);
    if (phaseGeometry.has_value() && descriptor.loopLength > 0U)
      voice.nativeIncrementQ15 = vsc32NativePitchPhaseIncrement(
          static_cast<float>(voice.baseIncrement), descriptor.loopLength);
    else
      voice.nativeIncrementQ15 = static_cast<std::uint32_t>(std::clamp(
          std::llround(voice.baseIncrement * 32768.0), 0LL,
          static_cast<long long>(std::numeric_limits<std::uint32_t>::max())));
    const Vsc32NativeTvfGainInputs gainInputs{
        partial.gainMap, partial.lower, partial.base, partial.upper,
        partial.envelope, partial.partialGain, partial.keyMap, partial.keyDepth,
        velocityParameter, tone.gainSource0c,
        mappedNote,
        drumKey == nullptr ? std::uint8_t{127U} : drumKey->level,
        descriptor.gainByte0, 0.09375F, 0.1F, 3.0267836848008045e-11F};
    voice.gain = bank->gainTablesPresent
        ? vsc32NativeTvfEnvelopeGain(gainInputs, bank->gainMapRows,
            bank->gainKeyMapRows, bank->gainCurve).value_or(0.0F)
        : vsc32NativeTvfEnvelopeGain(gainInputs,
            vsc32NativeLookupTables()).value_or(0.0F);
    voice.envelopeLevel = 1.0F;
    voice.drumVoice = drumKey != nullptr;
    if (drumKey != nullptr) {
      voice.drumPan = drumKey->pan;
      voice.drumReverbSend = drumKey->reverbSend;
      voice.drumChorusSend = drumKey->chorusSend;
      voice.drumDelaySend = drumKey->delaySend;
      voice.drumLevel = drumKey->level;
      voice.drumAssignGroup = drumKey->assignGroup;
    }
    voice.sameKeyMark = false;
    voice.sustained = false;
    voice.pendingAdmission = true;
    voice.active = true;
    if (partialIndex < tone.partials.size()) {
      // ADB90's bVar1 is the zone-selected runtime key byte read from
      // map+0x180+note.  The map is mutable under the NRPN/Data Entry path;
      // this lookup therefore remains stable for a voice even if later
      // controller events change the channel's map lane.
      configureVoiceTva(voice, tone.partials[partialIndex],
                        mappedNote,
                        velocityParameter);
      configureVoicePitchEnvelope(
          voice, tone.partials[partialIndex],
          mappedNote,
          velocityParameter);
      // Keep the exact TVF/LFO source fan-out alongside the TVA state. The
      // private lookup tables are not guessed here; their selectors and the
      // proven AFA08 level conversion are immutable voice preparation data.
      // FUN_001ADB90 supplies the native instrument selector through the
      // i2+0x51 producer lane; preserve that proven value instead of the
      // public API's neutral default.
      voice.tvf = vsc32TvfSourceContract(tone.partials[partialIndex], part.toneModify[2U]);
      if (bank->tvfDurationMapsPresent) {
        Vsc32NativeTvfDurationInputs durationInputs;
        durationInputs.durationSources = partial.tvfDurationSources;
        durationInputs.partControls = {part.toneModify[4U], part.toneModify[5U],
                                       64U, 64U, part.toneModify[6U]};
        durationInputs.key = mappedNote;
        durationInputs.attackMapSelector = partial.tvfDurationMapSelector;
        durationInputs.releaseMapSelector = partial.tvfReleaseMapSelector;
        durationInputs.attackKeyFollow = partial.tvfDurationKeyFollowSelector;
        durationInputs.releaseKeyFollow = partial.tvfReleaseKeyFollowSelector;
        durationInputs.admittedVelocity = velocityParameter;
        durationInputs.velocitySources = {partial.tvfSource3e, partial.tvfSource3f};
        const auto& tables = vsc32NativeLookupTables();
        if (const auto durations = vsc32NativeTvfDurations(durationInputs,
                bank->tvfDurationMapA, bank->tvfDurationMapB,
                tables.tvaIndex, tables.tvaDurationCurve); durations.has_value()) {
          voice.tvfEnvelopeState = vsc32NativeTvfEnvelopeConfigure(
              *durations, voice.tvf.levelFloats);
          voice.tvfEnvelopeEnabled = true;
        }
      }
      // ADB90's +0xC1/+0xC2/+0xC4/+0xC6 producer lanes are now carried on the
      // admitted voice.  A93D3's tone/+0x4D join is exact for the initialized
      // owner channel lane; a later private +0x308 adjustment remains an
      // explicit zero input until its callback writer is recovered.
      // ADB90 normalizes the raw tone nibble before B199D reads runtime C1:
      // only 0..3 are copied; every other raw selector becomes sine (0).
      voice.lfoWaveform = tone.lfoWaveform <= 3U ? tone.lfoWaveform : 0U;
      voice.lfoUpdateInterval = vsc32NativeLfoInterval(
          tone.lfoIntervalSource, 64U);
      const auto lfoFadeInterval = vsc32NativeLfoInterval(
          tone.lfoFadeSource, 0x40U);
      voice.lfoPhaseDenominator = vsc32NativeLfoPhaseDenominator(
          tone.lfoPhaseSource, 0x40U, 0);
      if (voice.lfoPhaseDenominator == 0U)
        voice.lfoPhaseDenominator = 1U;
      voice.lfo = {};
      if (lfoFadeInterval != 0U) {
        voice.lfo.fade = 0.0F;
        voice.lfoFadeStep = 1.0F / static_cast<float>(lfoFadeInterval);
      } else {
        voice.lfo.fade = 1.0F;
        voice.lfoFadeStep = 0.0F;
      }
      const auto& nativeTables = vsc32NativeLookupTables();
      const std::span<const std::uint8_t> velocityGainMap = bank->gainTablesPresent
          ? std::span<const std::uint8_t>(bank->gainMapRows)
          : nativeTables.tvfModulationMap;
      if (const auto baseScale = vsc32TvfBaseScale(
              voice.tvf.baseSelector, voice.tvf.baseInstrumentSelector,
              nativeTables.tvfBase); baseScale.has_value())
        voice.tvfBaseScale = *baseScale;
      if (const auto modulation = vsc32TvfModulation(
              voice.tvf.modulationSource, voice.tvf.modulationSource19,
              velocityParameter,
              velocityGainMap, nativeTables.tvfScale);
          modulation.has_value())
        voice.tvfVelocityModulation = *modulation;
      // AF8CF produces the base cutoff-domain offset from the selected
      // key-follow row. Velocity modulation is the envelope DEPTH (A8),
      // not an additive cutoff; AFA08's first target is not a base either.
      const Vsc32NativeTvfBaseVoiceInputs tvfBaseInputs{
          zoneKey, partial.tvfSource28, partial.tvfSource29,
          64U, 64U, 64U, false};
      if (const auto base = vsc32NativeTvfBaseVoice3c(tvfBaseInputs);
          base.has_value())
        voice.tvfBaseVoiceDomain = *base;
      const auto privateCallbacksApplied =
          configureVoicePrivateCallbacks(voice, tone.partials[partialIndex],
                                         tone.lfoPhaseSource);
      if (const auto rateMode = vsc32RateModeFor(sampleRate_);
          rateMode.has_value()) {
        // B21AD's raw cutoff join is exact up to the still-unrecovered packed
        // sample consumer: AF999 joins producer/instrument state, B20A4
        // converts the signed index, then the native rate/mode cap applies.
        // With a supplied private callback row, +0xb0 is already the exact
        // FUN_001AE672 writer output consumed by B21AD.  Do not overwrite it
        // with the public fallback producer join.  Without the row, retain
        // the previous scalar AF999 fallback and its explicit fail-closed
        // private lanes.
        const auto rawCutoff = voice.tvfBaseCutoffDomain;
        voice.tvfBaseCutoffDomain = rawCutoff;
        // AFB96's +0xA8 lane is proven as the envelope-depth operand. The
        // callback-owned live envelope value itself is not recovered yet.
        voice.tvfEnvelopeDepth = voice.tvfVelocityModulation;
        if (!privateCallbacksApplied)
          voice.tvfLfoDepth = vsc32NativeTvfLfoDepth(
              partial.tvfSource2a, kNativeTvfLfoScale);
        voice.tvfEnvelope = 0.0F;
        const auto converted = nativeExponent(*bank, rawCutoff);
        vsc32NativeTvfCoefficientRampConfigure(voice.tvfCoefficient,
            *rateMode, voice.tvf.filterMode, converted,
            voice.tvfBaseScale, nativeBlockFrames_);
        const auto capped = std::min(
            converted * voice.tvfBaseScale,
            vsc32TvfCutoffCap(*rateMode, 0U));
        voice.tvfCutoffHz = std::clamp(capped, 20.0F,
                                       static_cast<float>(sampleRate_ * 0.49));
        voice.tvfFilterEnabled = voice.tvfCutoffHz <
                                  static_cast<float>(sampleRate_ * 0.48);
        const auto packedCutoff = static_cast<std::uint32_t>(std::clamp(
            std::llround(capped), 0LL, 0xffffLL));
        voice.tvfPacked = {};
        voice.tvfPackedParameters.filterWord =
            static_cast<std::uint16_t>(packedCutoff);
        // D4E10's output select is a packed voice flag. The private
        // resonance/coefficient join is not present in the public partial
        // record, so keep that lane neutral instead of guessing a table value.
        voice.tvfPackedParameters.resonance = 0;
        voice.tvfPackedParameters.selectResonantOutput =
            vsc32SampleSelectResonantOutput(descriptor.loopMode);
        voice.tvfD4E10OwnerEnabled = false;
        if (bank->packedTvfOwnerStatesPresent && channel <
            bank->packedTvfOwnerStates.size()) {
          const auto& owner = bank->packedTvfOwnerStates[channel];
          auto& lane = voice.tvfD4E10Lane;
          lane = {};
          lane.phaseQ15 = static_cast<std::int32_t>(owner.lane106180);
          lane.phaseIncrementQ15 = static_cast<std::int32_t>(owner.lane106380);
          lane.phaseEndMinusOneQ15 = owner.lane105d80;
          lane.phaseLoopDeltaQ15 = owner.lane105f80;
          lane.filterHistory = static_cast<std::int16_t>(
              static_cast<std::uint16_t>(owner.lane106780));
          lane.filterCoefficient = static_cast<std::int16_t>(
              static_cast<std::uint16_t>(owner.lane106580));
          lane.filterCoefficientDelta = static_cast<std::int16_t>(
              static_cast<std::uint16_t>(owner.lane106680));
          lane.outputCoefficient = static_cast<std::int16_t>(
              static_cast<std::uint16_t>(owner.lane105780));
          lane.outputCoefficientDelta = static_cast<std::int16_t>(
              static_cast<std::uint16_t>(owner.lane105880));
          lane.accumulatorCoefficients = {
              static_cast<std::int16_t>(static_cast<std::uint16_t>(owner.lane105280)),
              static_cast<std::int16_t>(static_cast<std::uint16_t>(owner.lane105380)),
              static_cast<std::int16_t>(static_cast<std::uint16_t>(owner.lane105480)),
              static_cast<std::int16_t>(static_cast<std::uint16_t>(owner.lane105580)),
              static_cast<std::int16_t>(static_cast<std::uint16_t>(owner.lane105680))};
          lane.outputSelector = owner.maskSelector106872;
          const auto maxPhase = static_cast<std::uint64_t>(
              descriptor.sampleLength - 1U) << 15U;
          lane.accumulators.fill(0);
          // The raw +0xb4 pointer lane is intentionally ignored. Admission is
          // enabled only when the recovered fixed-point bounds fit this
          // prepared PCM descriptor; all reads then go through the span.
          voice.tvfD4E10OwnerEnabled =
              lane.phaseQ15 >= 0 &&
              static_cast<std::uint64_t>(lane.phaseQ15) <= maxPhase &&
              lane.phaseEndMinusOneQ15 >= 0 &&
              static_cast<std::uint64_t>(lane.phaseEndMinusOneQ15) <= maxPhase &&
              lane.phaseLoopDeltaQ15 > 0 &&
              static_cast<std::uint64_t>(lane.phaseLoopDeltaQ15) <=
                  (static_cast<std::uint64_t>(descriptor.sampleLength) << 15U) &&
              lane.outputSelector <= 2U;
        }
      }
    }
  };
  startVoice(sampleIndex, 0U);
  startVoice(secondarySampleIndex, 1U);
  lastPortamentoNote_[channel] = mappedNote;
  refreshPitch(channel);
  return true;
}

void Vsc32DryEngine::refreshPitch(const std::uint8_t channel) noexcept {
  for (auto& voice : voices_)
    if (voice.active && voice.channel == channel)
      refreshVoicePitch(voice);
}

void Vsc32DryEngine::refreshStaticPitch(Voice& voice) noexcept {
  if (voice.bank == nullptr || voice.toneIndex >= voice.bank->topology.tones.size() ||
      voice.sampleIndex >= voice.bank->topology.samples.size() || voice.partialIndex >= 2U)
    return;
  const auto& part = state_.part(0U, voice.channel);
  const auto& tone = voice.bank->topology.tones[voice.toneIndex];
  const auto& partial = tone.partials[voice.partialIndex];
  const auto& descriptor = voice.bank->topology.samples[voice.sampleIndex];
  Vsc32NativePitchBaseCentsInputs inputs;
  inputs.midiKey = voice.pitchedNote;
  inputs.useZoneKeyOverride = !voice.drumVoice;
  inputs.zoneKeyBase = static_cast<int>(voice.pitchedNote) +
                      std::clamp<int>(state_.module(0U).global.masterKeyShift, 40, 88);
  inputs.zoneKeyA = static_cast<std::uint8_t>(std::clamp<int>(part.masterCoarseTune, 40, 88));
  inputs.zoneKeyB = static_cast<std::uint8_t>(std::clamp<int>(part.keyShift, 40, 88));
  inputs.partialFine = partial.finePitch;
  inputs.partialCoarse = partial.coarsePitch;
  inputs.partialKeyFollow = partial.keyFollow;
  inputs.descriptorRootKey = descriptor.rootKey;
  inputs.descriptorPitch = descriptor.pitch;
  inputs.scaleTuning = vsc32NativeScaleTuneCents(
      part.scaleTuning[voice.pitchedNote % part.scaleTuning.size()]);
  const std::array<float, 128U> zeroCurve{};
  const std::span<const float> curve =
      tone.pitchCurveSelector < Vsc32PreparedBank::pitchCurveRowCount &&
          voice.bank->pitchCurveRowPresent[tone.pitchCurveSelector]
      ? std::span<const float>(voice.bank->pitchCurveRows[tone.pitchCurveSelector])
      : std::span<const float>(zeroCurve);
  if (const auto pitch = vsc32NativePitchBaseCents(inputs, curve); pitch.has_value())
    voice.pitchBaseCents = *pitch;
}

void Vsc32DryEngine::refreshVoicePitch(Voice& voice) noexcept {
  if (!voice.active || !std::isfinite(sampleRate_) || sampleRate_ <= 0.0)
    return;
  const auto& part = state_.part(0U, voice.channel);
  if (voice.toneIndex < voice.bank->topology.tones.size() && voice.partialIndex < 2U) {
    const auto& tone = voice.bank->topology.tones[voice.toneIndex];
    const auto& partial = tone.partials[voice.partialIndex];
    // The original callback joins use all five normal controller producers;
    // explicit captured aggregate rows replace (never add to) those sums.
    (void)configureVoicePrivateCallbacks(voice, partial, tone.lfoPhaseSource);
    voice.lfoUpdateInterval = vsc32NativeLfoInterval(tone.lfoIntervalSource,
                                                    part.toneModify[7U]);
    if (const auto scale = vsc32TvfBaseScale(partial.tvfSource25,
            part.toneModify[2U], vsc32NativeLookupTables().tvfBase); scale.has_value())
      voice.tvfBaseScale = *scale;
  }
  // The owner master-tune handler writes a 0.1-cent global offset, while the
  // shared ADEL reducer exposes standard RPN coarse/fine and GS master-key
  // shift lanes. Join them here so controller changes retune active voices;
  // sample selection and the immutable pitch/TVF admission bases stay fixed.
  const auto partTuneCents =
      vsc32NativeFineTuneCents(part.masterFineTune);
  const auto pitchDomain = vsc32NativePitchDomain(
      voice.lfo.output, voice.pitchLfoDepthCents, voice.pitchRuntimeCents,
      voice.pitchEnvelopeCents, voice.pitchPortamentoCents);
  const auto totalCents = static_cast<double>(
      pitchDomain + globalFineTuneCents_ + globalCoarseTuneCents_ +
      partTuneCents);
  // Apply the ORIGINAL rate-origin before the converter's biased/truncated
  // index. Scaling a converted result afterwards loses its negative-index
  // edge behaviour. Do not also multiply by 22050/outputRate here.
  const auto rateOrigin = sampleRate_ == 44100.0 ? -1200.0F :
                          sampleRate_ == 11025.0 ? 1200.0F : 0.0F;
  voice.increment = nativeExponent(*voice.bank,
      static_cast<float>(totalCents) + rateOrigin);
  const auto& descriptor = voice.bank->topology.samples[voice.sampleIndex];
  const auto phaseGeometry = vsc32NativePhaseGeometry(
      descriptor.sampleLength, descriptor.loopLength);
  if (phaseGeometry.has_value() && descriptor.loopLength > 0U)
    voice.nativeIncrementQ15 = vsc32NativePitchPhaseIncrement(
        static_cast<float>(voice.increment), descriptor.loopLength);
  else
    voice.nativeIncrementQ15 = static_cast<std::uint32_t>(std::clamp(
        static_cast<long long>(std::trunc(voice.increment * 32768.0)), 0LL,
        static_cast<long long>(std::numeric_limits<std::uint32_t>::max())));
}

void Vsc32DryEngine::advanceVoicePortamento(Voice& voice) noexcept {
  if (!voice.active || !voice.portamentoEnabled ||
      voice.portamentoDuration == 0U)
    return;
  Vsc32NativePortamentoRampState ramp{
      voice.pitchPortamentoCents, voice.portamentoStepCents,
      voice.portamentoTargetCents, voice.portamentoTick,
      voice.portamentoDuration};
  vsc32NativePortamentoRampStep(ramp);
  voice.pitchPortamentoCents = ramp.currentCents;
  voice.portamentoStepCents = ramp.stepCents;
  voice.portamentoTick = ramp.tick;
}

void Vsc32DryEngine::renderFrame(float& left, float& right) noexcept {
  left = right = 0.0F;
  float reverbInput = 0.0F;
  float chorusInput = 0.0F;
  float delayInput = 0.0F;
  for (auto& voice : voices_) {
    if (!voice.active) continue;
    // Original queue admission becomes an active PCM lane in B0813, at a
    // native quantum boundary. A pending note must not silently advance its
    // sample cursor while waiting for that boundary.
    if (voice.pendingAdmission && controlFrame_ != 0U) continue;
    if (controlFrame_ == 0U) {
      const auto& descriptor = voice.bank->topology.samples[voice.sampleIndex];
      const auto phaseGeometry = vsc32NativePhaseGeometry(
          descriptor.sampleLength, descriptor.loopLength);
      // ADB90 normalizes descriptor+0x0a bit1 (raw mask2) into param+C0.
      // B0813 compares packed phase/boundary UNSIGNED at the control tick
      // and disables the PCM lane immediately, without a TVA release tail.
      if ((descriptor.loopMode & 2U) != 0U &&
          phaseGeometry.has_value() && descriptor.loopLength > 0U &&
          static_cast<std::uint32_t>(voice.nativePhaseQ15) >=
              static_cast<std::uint32_t>(phaseGeometry->oneShotBoundaryQ15)) {
        voice.active = false;
        continue;
      }
      if (voice.pendingAdmission) {
        // Repaired B0813 proves an INITIAL LFO/TVA/TVF pass followed by the
        // regular pass below. First PCM uses the initial gain/coefficient,
        // then ramps to the regular target; it does not start from zero.
        (void)vsc32NativeLfoStep(voice.lfo, voice.lfoWaveform,
            voice.lfoPhaseDenominator, voice.lfoUpdateInterval, voice.lfoFadeStep);
        voice.tva.setLfoScale(voice.lfo.output);
        voice.tva.step();
        voice.envelopeLevel = voice.tva.gain();
        if (voice.tvfEnvelopeEnabled) {
          vsc32NativeTvfEnvelopeStep(voice.tvfEnvelopeState);
          voice.tvfEnvelope = voice.tvfEnvelopeState.current;
        }
        if (const auto mode = vsc32RateModeFor(sampleRate_); mode.has_value()) {
          const auto domain = voice.tvfBaseCutoffDomain +
              voice.lfo.output * voice.tvfLfoDepth +
              voice.tvfEnvelope * voice.tvfEnvelopeDepth;
          vsc32NativeTvfCoefficientRampConfigure(voice.tvfCoefficient,
              *mode, voice.tvf.filterMode, nativeExponent(*voice.bank, domain),
              voice.tvfBaseScale, nativeBlockFrames_);
        }
        voice.pendingAdmission = false;
      }
      advanceVoicePortamento(voice);
      advanceVoicePitchEnvelope(voice);
    // B199D is a per-voice producer clock.  Private callback operands are
    // admitted at note setup only when the caller supplied the exact
    // aggregate rows; otherwise the voice remains on explicit zero lanes.
    (void)vsc32NativeLfoStep(voice.lfo, voice.lfoWaveform,
                             voice.lfoPhaseDenominator,
                             voice.lfoUpdateInterval, voice.lfoFadeStep);
    // Owner order is B199D -> B1BD5 -> B21AD -> B1E79.  Feed the newly
    // evaluated LFO output into the TVA consumer before advancing its stage.
    voice.tva.setLfoScale(voice.lfo.output);
    voice.tva.step();
    voice.rankingScore = voice.tva.runtime().current; // B0813 1B1679..1B1684
    // B1E79 is now the live per-voice pitch consumer. Any private callback
    // slots not supplied by preparation remain explicit zero operands.
    refreshVoicePitch(voice);
    const auto envelopeTarget = voice.tva.gain();
    voice.envelopeStep = (envelopeTarget - voice.envelopeLevel) /
                        static_cast<float>(nativeBlockFrames_);
    if (voice.tva.runtime().completion) {
      voice.active = false;
      continue;
    }
    if (voice.tvfEnvelopeEnabled) {
      vsc32NativeTvfEnvelopeStep(voice.tvfEnvelopeState);
      voice.tvfEnvelope = voice.tvfEnvelopeState.current;
    }
    if (const auto rateMode = vsc32RateModeFor(sampleRate_);
        rateMode.has_value()) {
      // B21AD is the live per-voice TVF consumer. Callback-owned envelope
      // inputs are fail-closed unless their aggregate rows were supplied.
      const auto cutoffDomain = voice.tvfBaseCutoffDomain +
          voice.lfo.output * voice.tvfLfoDepth +
          voice.tvfEnvelope * voice.tvfEnvelopeDepth;
      vsc32NativeTvfCoefficientRampConfigure(voice.tvfCoefficient,
          *rateMode, voice.tvf.filterMode,
          nativeExponent(*voice.bank, cutoffDomain), voice.tvfBaseScale,
          nativeBlockFrames_);
      voice.tvfCutoffHz = voice.tvfCoefficient.cutoffHz;
      voice.tvfFilterEnabled = voice.tvfCoefficient.outputSelector != 0U;
    }
    }
    auto sample = sampleAt(voice);
    if (voice.tvfFilterEnabled) {
      // D4E10's packed two-history TVF core is the native consumer at the
      // recovered B21AD cutoff boundary. An admitted owner row takes the
      // exact lane path; otherwise the explicit bounded filter-word fallback
      // remains in force.
      if (voice.tvfD4E10OwnerEnabled) {
        const auto& descriptor = voice.bank->topology.samples[voice.sampleIndex];
        sample = vsc32NativeD4E10LaneStep(
            voice.tvfD4E10Lane,
            std::span<const std::int8_t>(voice.bank->pcm).subspan(
                descriptor.pcmOffset, descriptor.sampleLength),
            descriptor.sampleLength, descriptor.loopLength,
            descriptor.loopMode);
      } else {
        // Native mode 0/1 is a one-history low-pass/residual selector, not
        // a fabricated two-history resonance filter. Phase is supplied by
        // the same main Q15 cursor; gain/routing remain the bounded float
        // path outside this exact signed-word filter operation.
        auto& lane = voice.tvfD4E10Lane;
        lane.phaseQ15 = static_cast<std::int32_t>(voice.nativePhaseQ15);
        lane.phaseIncrementQ15 = 0;
        lane.phaseEndMinusOneQ15 = std::numeric_limits<std::int32_t>::max();
        lane.phaseLoopDeltaQ15 = 0;
        lane.filterCoefficient = voice.tvfCoefficient.currentFixed;
        lane.filterCoefficientDelta = 0;
        lane.outputCoefficient = 32767;
        lane.outputCoefficientDelta = 0;
        lane.outputSelector = voice.tvfCoefficient.outputSelector;
        const auto& descriptor = voice.bank->topology.samples[voice.sampleIndex];
        sample = vsc32NativeD4E10LaneStep(lane,
            std::span<const std::int8_t>(voice.bank->pcm).subspan(
                descriptor.pcmOffset, descriptor.sampleLength),
            descriptor.sampleLength, descriptor.loopLength, descriptor.loopMode);
      }
      voice.tvfFilterState = sample;
    } else {
      voice.tvfFilterState = sample;
      voice.tvfPacked = {};
    }
    const auto& part = state_.part(0U, voice.channel);
    const auto& global = state_.global(0U);
    const auto routedSample = sample * voice.envelopeLevel;
    if (voice.bank->panTablePresent) {
      const auto partialPan = voice.bank->topology.tones[voice.toneIndex]
                                  .partials[voice.partialIndex].panSource9;
      // A4990 joins five bytes, then reads asymmetric table coordinates.
      // The admission-node pan lane is initialized64. A requested random-pan
      // controller path is not claimed by this initialized-lane subset.
      const auto index = static_cast<std::size_t>(std::clamp(
          static_cast<int>(partialPan) + (voice.drumVoice ? voice.drumPan : 64) +
              64 + static_cast<int>(global.masterPan) + static_cast<int>(part.pan) - 256,
          1, 127));
      left += routedSample * voice.bank->panTable[128U - index];
      right += routedSample * voice.bank->panTable[index];
    } else {
      // Explicit compatibility fallback without prepared owner evidence.
      const auto panValue = voice.drumVoice ? voice.drumPan : part.pan;
      const auto pan = std::clamp((static_cast<float>(panValue) +
          static_cast<float>(global.masterPan) - 64.0F) / 127.0F, 0.0F, 1.0F);
      constexpr float halfPi = 1.57079632679489661923F;
      left += routedSample * std::cos(pan * halfPi);
      right += routedSample * std::sin(pan * halfPi);
    }
    reverbInput += routedSample * static_cast<float>(
        voice.drumVoice ? voice.drumReverbSend : part.reverbSend) / 127.0F;
    chorusInput += routedSample * static_cast<float>(
        voice.drumVoice ? voice.drumChorusSend : part.chorusSend) / 127.0F;
    delayInput += routedSample * static_cast<float>(
        voice.drumVoice ? voice.drumDelaySend : part.delaySend) / 127.0F;
    // The packed renderer multiplies by the old output coefficient, then
    // advances its ramp. Preserve that order in the bounded float lane too.
    voice.envelopeLevel += voice.envelopeStep;
    vsc32NativeTvfCoefficientRampStep(voice.tvfCoefficient);
    advance(voice);
  }
  if (++controlFrame_ == nativeBlockFrames_) controlFrame_ = 0U;
  const auto& global = state_.global(0U);
  if (effects_ != nullptr)
    effects_->process(reverbInput, chorusInput, delayInput, global, left, right);
  left = std::clamp(left, -1.0F, 1.0F);
  right = std::clamp(right, -1.0F, 1.0F);
}

RenderStatus Vsc32DryEngine::render(const RenderBlock block) noexcept {
  if (!std::isfinite(sampleRate_) || nativeBlockFrames_ == 0U || maximumBlockSize_ == 0U ||
      block.left.size() != block.right.size() || block.left.size() > maximumBlockSize_)
    return RenderStatus::invalidBuffer;
  std::uint32_t previousOffset = 0U;
  bool first = true;
  for (const auto& event : block.events) {
    if (event.sampleOffset > block.left.size() ||
        (!first && event.sampleOffset < previousOffset))
      return RenderStatus::eventOrderViolation;
    if ((event.type == EventType::midi1 && event.midiSize > event.midi.size()) ||
        (event.type == EventType::sysex && event.sysex.empty()) ||
        (event.type != EventType::midi1 && event.type != EventType::sysex))
      return RenderStatus::unsupportedEvent;
    previousOffset = event.sampleOffset;
    first = false;
  }
  std::size_t eventIndex = 0U;
  for (std::uint32_t frame = 0U; frame < block.left.size(); ++frame) {
    while (eventIndex < block.events.size() && block.events[eventIndex].sampleOffset == frame)
      if (!applyEvent(block.events[eventIndex++])) return RenderStatus::unsupportedEvent;
    renderFrame(block.left[frame], block.right[frame]);
  }
  while (eventIndex < block.events.size())
    if (!applyEvent(block.events[eventIndex++])) return RenderStatus::unsupportedEvent;
  return RenderStatus::ok;
}

RenderStatus Vsc32DryEngine::renderPcm16(const Pcm16RenderBlock block) noexcept {
  if (block.left.size() != block.right.size() || block.left.size() > maximumBlockSize_ ||
      !std::isfinite(sampleRate_) || nativeBlockFrames_ == 0U || maximumBlockSize_ == 0U)
    return RenderStatus::invalidBuffer;
  std::uint32_t previousOffset = 0U;
  bool first = true;
  for (const auto& event : block.events) {
    if (event.sampleOffset > block.left.size() ||
        (!first && event.sampleOffset < previousOffset))
      return RenderStatus::eventOrderViolation;
    if ((event.type == EventType::midi1 && event.midiSize > event.midi.size()) ||
        (event.type == EventType::sysex && event.sysex.empty()) ||
        (event.type != EventType::midi1 && event.type != EventType::sysex))
      return RenderStatus::unsupportedEvent;
    previousOffset = event.sampleOffset;
    first = false;
  }
  std::size_t eventIndex = 0U;
  for (std::uint32_t frame = 0U; frame < block.left.size(); ++frame) {
    while (eventIndex < block.events.size() &&
           block.events[eventIndex].sampleOffset == frame)
      if (!applyEvent(block.events[eventIndex++])) return RenderStatus::unsupportedEvent;
    float left = 0.0F;
    float right = 0.0F;
    renderFrame(left, right);
    block.left[frame] = floatToPcm16(left);
    block.right[frame] = floatToPcm16(right);
  }
  while (eventIndex < block.events.size())
    if (!applyEvent(block.events[eventIndex++])) return RenderStatus::unsupportedEvent;
  return RenderStatus::ok;
}

void Vsc32DryEngine::reset() noexcept {
  state_.reset(MidiResetMode::gs);
  if (effects_ != nullptr) effects_->reset();
  sustain_.fill(false);
  sostenuto_.fill(false);
  voiceReserve_ = kNativeVoiceReserve;
  controlFrame_ = 0U;
  globalFineTuneCents_ = 0.0F;
  globalCoarseTuneCents_ = 0.0F;
  selectedDrumKits_.fill(0U);
  for (auto& debt : noteOffDebt_) debt.fill(0U);
  polyphonic_.fill(true);
  nativeParameterSelect_.fill(0x3fffU);
  channelIngress_.fill({});
  lastPortamentoNote_.fill(0xffU);
  for (auto& controller : controllers_) vsc32ResetControllerState(controller);
  for (auto& map : nativeKeyMap_)
    for (std::size_t note = 0U; note < map.size(); ++note)
      map[note] = static_cast<std::uint8_t>(note);
  for (auto& voice : voices_) voice = {};
  nextStartOrder_ = 1U;
  nextListOrder_ = 1U;
  voiceStealCount_ = 0U;
}

std::size_t Vsc32DryEngine::activeVoiceCount() const noexcept {
  return static_cast<std::size_t>(std::count_if(
    voices_.begin(), voices_.end(), [](const auto& voice) { return voice.active; }));
}

std::size_t Vsc32DryEngine::activeVoiceCount(
    const std::uint8_t part, const std::uint8_t note) const noexcept {
  if (part >= 16U || note >= 128U) return 0U;
  return static_cast<std::size_t>(std::count_if(voices_.begin(), voices_.end(),
      [part, note](const Voice& voice) {
        return voice.active && voice.channel == part && voice.note == note;
      }));
}

} // namespace gehenna::adel::backends
