#include "gehenna/adel/backends/sc88_realtime.h"
#include "gehenna/adel/backends/sccore_reference.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <tuple>

namespace gehenna::adel::backends {

namespace {

constexpr std::size_t effectBufferFrames = 65'536U;
constexpr float twoPi = 6.28318530717958647692F;

[[nodiscard]] std::size_t delayedIndex(
    const std::size_t write, const std::size_t delay) noexcept {
  return (write + effectBufferFrames - delay) % effectBufferFrames;
}

[[nodiscard]] float readFractionalDelay(
    const std::array<float, effectBufferFrames>& buffer,
    const std::array<std::uint32_t, effectBufferFrames>& stamps,
    const std::uint32_t generation, const std::size_t write,
    const float delayFrames) noexcept {
  auto position = static_cast<float>(write) - delayFrames;
  while (position < 0.0F) position += static_cast<float>(effectBufferFrames);
  const auto first = static_cast<std::size_t>(position) % effectBufferFrames;
  const auto second = (first + 1U) % effectBufferFrames;
  const auto fraction = position - std::floor(position);
  const auto firstValue = stamps[first] == generation ? buffer[first] : 0.0F;
  const auto secondValue = stamps[second] == generation ? buffer[second] : 0.0F;
  return firstValue + (secondValue - firstValue) * fraction;
}

[[nodiscard]] float readDelay(
    const std::array<float, effectBufferFrames>& buffer,
    const std::array<std::uint32_t, effectBufferFrames>& stamps,
    const std::uint32_t generation, const std::size_t write,
    const std::size_t delay) noexcept {
  const auto index = delayedIndex(write, delay);
  return stamps[index] == generation ? buffer[index] : 0.0F;
}

[[nodiscard]] float normalizedParameter(const std::uint8_t value) noexcept {
  return static_cast<float>(value) / 127.0F;
}

[[nodiscard]] float vsc32LevelGain(const std::uint8_t value) noexcept {
  const auto normalized = normalizedParameter(value);
  return normalized * std::sqrt(normalized);
}

[[nodiscard]] Sc88DryTvaParameters vsc32TvaParameters(
    const Sc88DryAlphaPartial& partial,
    const std::uint8_t velocity) noexcept {
  const auto& raw = partial.vsc32Parameters;
  Sc88DryTvaParameters result;
  result.outputTrim = 1.0F;
  result.toneCommonGain = std::sqrt(vsc32LevelGain(partial.vsc32ToneLevel));
  result.partialLevelGain = vsc32LevelGain(raw[69U]);
  const auto velocityGain = normalizedParameter(velocity);
  result.velocityGain = velocityGain * velocityGain;
  result.levelGain = result.outputTrim * result.toneCommonGain *
      result.partialLevelGain * result.velocityGain;
  for (std::size_t index = 0U; index < result.stageLevels.size(); ++index)
    result.stageLevels[index] = normalizedParameter(raw[74U + index]);
  for (std::size_t index = 0U; index < result.stageSeconds.size(); ++index) {
    result.stageSeconds[index] = sc88EnvelopeTimeSeconds(raw[78U + index]);
    result.stageExponential[index] = (raw[78U + index] & 0x80U) == 0U;
  }
  return result;
}

[[nodiscard]] Sc88DryTvfParameters vsc32TvfParameters(
    const Sc88DryAlphaPartial& partial,
    const double sampleRate,
    const std::uint8_t midiNote) noexcept {
  const auto& raw = partial.vsc32Parameters;
  Sc88DryTvfParameters result;
  result.mode = raw[39U] == 0U
      ? Sc88DryTvfParameters::Mode::lowPass
      : raw[39U] == 1U
          ? Sc88DryTvfParameters::Mode::highPass
          : Sc88DryTvfParameters::Mode::bypass;
  const auto keyFollow = static_cast<double>(static_cast<int>(raw[41U]) - 64);
  const auto base = static_cast<double>(raw[37U]) +
      (static_cast<double>(midiNote) - 64.0) * keyFollow / 10.0;
  const auto depth = static_cast<double>(static_cast<int>(raw[44U]) - 64);
  result.initialCutoffHz = sc88TvfCutoffHz(base, sampleRate);
  for (std::size_t index = 0U; index < result.stageCutoffHz.size(); ++index) {
    const auto level = static_cast<double>(static_cast<int>(raw[45U + index]) - 64);
    result.stageCutoffHz[index] = sc88TvfCutoffHz(
        base + level * depth / 32.0, sampleRate);
    result.stageSeconds[index] = sc88EnvelopeTimeSeconds(raw[50U + index]);
  }
  result.resonanceQ = std::clamp(
      0.707 + std::abs(static_cast<double>(static_cast<int>(raw[38U]) - 64)) /
          16.0,
      0.5, 8.0);
  return result;
}

} // namespace

struct Sc88DryAlphaEngine::EffectState {
  std::array<float, effectBufferFrames> chorusLeft{};
  std::array<float, effectBufferFrames> chorusRight{};
  std::array<std::uint32_t, effectBufferFrames> chorusStamps{};
  std::array<float, effectBufferFrames> delayLeft{};
  std::array<float, effectBufferFrames> delayRight{};
  std::array<std::uint32_t, effectBufferFrames> delayStamps{};
  std::array<float, effectBufferFrames> reverbLeft{};
  std::array<float, effectBufferFrames> reverbRight{};
  std::array<std::uint32_t, effectBufferFrames> reverbStamps{};
  std::size_t chorusWrite{};
  std::size_t delayWrite{};
  std::size_t reverbWrite{};
  std::uint32_t generation{1U};
  float chorusPhase{};
  float reverbDampingLeft{};
  float reverbDampingRight{};
};

Sc88DryAlphaEngine::Sc88DryAlphaEngine(
    const std::span<const Sc88PreparedDryWave> waves,
    const std::span<const Sc88DryAlphaPatch> patches,
    const Sc88DryInterpolationKernel& interpolationKernel,
    const double sampleRate,
    const std::uint32_t maximumBlockSize)
  : Sc88DryAlphaEngine(waves, patches, interpolationKernel,
        []() -> const SccoreReferenceTables& {
          static const SccoreReferenceTables empty;
          return empty;
        }(), sampleRate, maximumBlockSize) {}

Sc88DryAlphaEngine::Sc88DryAlphaEngine(
    const std::span<const Sc88PreparedDryWave> waves,
    const std::span<const Sc88DryAlphaPatch> patches,
    const Sc88DryInterpolationKernel& interpolationKernel,
    const SccoreReferenceTables& referenceTables,
    const double sampleRate,
    const std::uint32_t maximumBlockSize)
  : waves_(waves), patches_(patches), interpolationKernel_(&interpolationKernel),
    referenceTables_(&referenceTables),
    sampleRate_(sampleRate),
    maximumBlockSize_(maximumBlockSize), effects_(std::make_unique<EffectState>()) {}

Sc88DryAlphaEngine::~Sc88DryAlphaEngine() = default;

const Sc88DryAlphaPatch* Sc88DryAlphaEngine::findPatch(
    const GsToneMap toneMap, const std::uint8_t bankMsb,
    const std::uint8_t program) const noexcept {
  const auto key = std::tuple{toneMap, bankMsb, program};
  const auto match = std::lower_bound(
      patches_.begin(), patches_.end(), key,
      [](const auto& patch, const auto& coordinate) {
        return std::tuple{patch.toneMap, patch.bankMsb, patch.program} < coordinate;
      });
  if (match != patches_.end() && match->toneMap == toneMap &&
      match->bankMsb == bankMsb && match->program == program)
    return &*match;
  return bankMsb == 0U ? nullptr : findPatch(toneMap, 0U, program);
}

Sc88DryAlphaEngine::Voice& Sc88DryAlphaEngine::allocateVoice() noexcept {
  for (auto& voice : voices_)
    if (!voice.active) return voice;

  Voice* selected = nullptr;
  for (auto& voice : voices_) {
    if (voice.keyReleased &&
        (selected == nullptr || voice.startOrder < selected->startOrder))
      selected = &voice;
  }
  if (selected == nullptr) {
    selected = &*std::min_element(voices_.begin(), voices_.end(),
        [](const auto& left, const auto& right) {
          return left.startOrder < right.startOrder;
        });
  }
  ++voiceStealCount_;
  return *selected;
}

void Sc88DryAlphaEngine::refreshPitch(const std::uint8_t channel) noexcept {
  const auto& part = state_.part(0, channel);
  for (auto& voice : voices_) {
    if (!voice.active || voice.channel != channel) continue;
    const auto semitones = sc88GsPitchOffsetSemitones(
        part, state_.global(0), voice.note, voice.partialPitchKeyFollowQ14);
    voice.wave.setDynamicPitchRatio(std::exp2(semitones / 12.0));
  }
}

void Sc88DryAlphaEngine::releaseNote(
    const std::uint8_t channel, const std::uint8_t note) noexcept {
  std::uint64_t noteId = 0U;
  for (const auto& voice : voices_) {
    if (voice.active && voice.channel == channel && voice.note == note &&
        !voice.keyReleased) {
      noteId = voice.noteId;
      break;
    }
  }
  if (noteId == 0U) return;
  for (auto& voice : voices_) {
    if (!voice.active || voice.noteId != noteId) continue;
    voice.keyReleased = true;
    if (!sustain_[channel]) {
      voice.tva.noteOff();
      voice.tvf.noteOff();
    }
  }
}

void Sc88DryAlphaEngine::releaseSustained(const std::uint8_t channel) noexcept {
  for (auto& voice : voices_) {
    if (!voice.active || voice.channel != channel || !voice.keyReleased) continue;
    voice.tva.noteOff();
    voice.tvf.noteOff();
  }
}

void Sc88DryAlphaEngine::applyEvent(const RenderEvent& event) noexcept {
  if (event.type != EventType::midi1 || event.midiSize < 1U) return;
  const auto status = event.midi[0];
  if (status < 0x80U || status >= 0xf0U) return;
  const auto command = static_cast<std::uint8_t>(status & 0xf0U);
  const auto channel = static_cast<std::uint8_t>(status & 0x0fU);
  const auto data1 = event.midiSize >= 2U ? event.midi[1] : std::uint8_t{};
  const auto data2 = event.midiSize >= 3U ? event.midi[2] : std::uint8_t{};
  const auto applied = state_.applyMidi1(
      std::span<const std::uint8_t>{event.midi.data(), event.midiSize});

  if (applied == MidiApplyResult::reset) {
    for (auto& voice : voices_) voice = {};
    sustain_.fill(false);
    resetEffects();
    return;
  }

  if (command == 0xb0U && data1 == 64U) {
    const auto wasSustained = sustain_[channel];
    sustain_[channel] = data2 >= 64U;
    if (wasSustained && !sustain_[channel]) releaseSustained(channel);
  } else if (command == 0xb0U && data1 == 121U) {
    sustain_[channel] = false;
    releaseSustained(channel);
  } else if (command == 0xb0U && data1 == 120U) {
    for (auto& voice : voices_)
      if (voice.active && voice.channel == channel) voice = {};
  } else if (command == 0xb0U && data1 == 123U) {
    for (auto& voice : voices_) {
      if (!voice.active || voice.channel != channel || voice.keyReleased) continue;
      voice.keyReleased = true;
      if (!sustain_[channel]) {
        voice.tva.noteOff();
        voice.tvf.noteOff();
      }
    }
  }

  refreshPitch(channel);
  const auto noteOff = command == 0x80U || (command == 0x90U && data2 == 0U);
  if (noteOff) {
    releaseNote(channel, data1);
    return;
  }
  if (command != 0x90U || event.midiSize < 3U || data2 == 0U) return;

  const auto& part = state_.part(0, channel);
  if (part.drumPart() ||
      (part.tone.resolvedMap != GsToneMap::sc88 &&
       part.tone.resolvedMap != GsToneMap::sc88Pro &&
       part.tone.resolvedMap != GsToneMap::sc8820))
    return;
  const auto* patch = findPatch(
      part.tone.resolvedMap, part.tone.bankMsb, part.tone.program);
  if (patch == nullptr || data1 >= 128U) return;

  const auto noteId = nextNoteId_++;
  for (std::size_t partialIndex = 0; partialIndex < patch->partialCount; ++partialIndex) {
    const auto& partial = patch->partials[partialIndex];
    const auto& binding = partial.notes[data1];
    if (!binding.valid() || binding.waveIndex >= waves_.size()) continue;
    const auto directPitch = binding.directInitialPitchRatio > 0.0 &&
        binding.directSustainPitchRatio > 0.0;
    const auto pitch = directPitch
        ? Sc88DryPitch{
              provisionalSc88RootPhaseIncrement(sampleRate_) *
                  binding.directInitialPitchRatio,
              provisionalSc88RootPhaseIncrement(sampleRate_) *
                  binding.directSustainPitchRatio,
              0.0, 0.0}
        : resolveSc88DryPitch(binding.pitch, sampleRate_);
    if (!pitch.valid()) continue;

    auto& voice = allocateVoice();
    voice = {};
    const auto interpolation = partial.source == Sc88DryAlphaSource::vsc32
        ? Sc88DryInterpolation::linearApproximation
        : Sc88DryInterpolation::sccoreFourTapFir;
    if (!voice.wave.start(waves_[binding.waveIndex], 127U,
                          pitch.initialPhaseIncrement,
                          pitch.sustainPhaseIncrement,
                          interpolation,
                          interpolationKernel_))
      continue;
    const auto tva = partial.source == Sc88DryAlphaSource::sccoreReference
        ? sccoreReferenceTvaParameters(
              partial, binding, *referenceTables_, data1, data2)
        : partial.source == Sc88DryAlphaSource::vsc32
            ? vsc32TvaParameters(partial, data2)
            : provisionalSc88TvaParameters(
                  partial.forensics, partial.rawToneCommonLevel, data2);
    if (tva.levelGain == 0.0F || std::all_of(
            tva.stageLevels.begin(), tva.stageLevels.end(),
            [](const float level) { return level == 0.0F; })) {
      voice = {};
      continue;
    }
    const auto tvf = partial.source == Sc88DryAlphaSource::vsc32
        ? vsc32TvfParameters(partial, sampleRate_, data1)
        : provisionalSc88TvfParameters(
              partial.forensics, sampleRate_, data1);
    if (!voice.tva.configure(sampleRate_, tva) ||
        !voice.tvf.configure(sampleRate_, tvf)) {
      voice = {};
      continue;
    }
    voice.noteId = noteId;
    voice.startOrder = nextStartOrder_++;
    voice.channel = channel;
    voice.note = data1;
    voice.partialPan = partial.forensics.pan;
    voice.partialPitchKeyFollowQ14 = partial.forensics.rawPitchKeyFollow;
    voice.active = true;
    voice.tva.noteOn();
    voice.tvf.noteOn();
    const auto semitones = sc88GsPitchOffsetSemitones(
        part, state_.global(0), data1, voice.partialPitchKeyFollowQ14);
    voice.wave.setDynamicPitchRatio(std::exp2(semitones / 12.0));
  }
}

void Sc88DryAlphaEngine::renderFrame(float& left, float& right) noexcept {
  left = 0.0F;
  right = 0.0F;
  float reverbInputLeft = 0.0F;
  float reverbInputRight = 0.0F;
  float chorusInputLeft = 0.0F;
  float chorusInputRight = 0.0F;
  float delayInputLeft = 0.0F;
  float delayInputRight = 0.0F;
  constexpr float halfPi = 1.57079632679489661923F;
  for (auto& voice : voices_) {
    if (!voice.active) continue;
    auto sample = voice.tva.process(voice.tvf.process(voice.wave.renderNext()));
    const auto& part = state_.part(0, voice.channel);
    sample *= static_cast<float>(part.volume) / 127.0F *
              static_cast<float>(part.expression) / 127.0F;
    const auto pan = std::clamp(
        (static_cast<float>(part.pan) - 64.0F +
         static_cast<float>(voice.partialPan)) / 127.0F + 0.5F,
        0.0F, 1.0F);
    const auto voiceLeft = sample * std::cos(pan * halfPi);
    const auto voiceRight = sample * std::sin(pan * halfPi);
    left += voiceLeft;
    right += voiceRight;
    const auto reverbSend = normalizedParameter(part.reverbSend);
    const auto chorusSend = normalizedParameter(part.chorusSend);
    const auto delaySend = normalizedParameter(part.delaySend);
    reverbInputLeft += voiceLeft * reverbSend;
    reverbInputRight += voiceRight * reverbSend;
    chorusInputLeft += voiceLeft * chorusSend;
    chorusInputRight += voiceRight * chorusSend;
    delayInputLeft += voiceLeft * delaySend;
    delayInputRight += voiceRight * delaySend;
    if (!voice.wave.active() || !voice.tva.active()) voice.active = false;
  }

  auto& effects = *effects_;
  const auto& globals = state_.global(0);

  const auto chorusDelay = std::clamp(
      static_cast<float>(sampleRate_) *
          (0.006F + normalizedParameter(globals.chorus.delay) * 0.018F),
      2.0F, static_cast<float>(effectBufferFrames - 2U));
  const auto chorusDepth = std::clamp(
      static_cast<float>(sampleRate_) *
          (0.001F + normalizedParameter(globals.chorus.depth) * 0.006F),
      1.0F, chorusDelay - 1.0F);
  const auto modulation = std::sin(effects.chorusPhase) * chorusDepth;
  const auto chorusWetLeft = readFractionalDelay(
      effects.chorusLeft, effects.chorusStamps, effects.generation,
      effects.chorusWrite, chorusDelay + modulation);
  const auto chorusWetRight = readFractionalDelay(
      effects.chorusRight, effects.chorusStamps, effects.generation,
      effects.chorusWrite, chorusDelay - modulation);
  const auto chorusFeedback = normalizedParameter(globals.chorus.feedback) * 0.35F;
  effects.chorusLeft[effects.chorusWrite] =
      chorusInputLeft + chorusWetLeft * chorusFeedback;
  effects.chorusRight[effects.chorusWrite] =
      chorusInputRight + chorusWetRight * chorusFeedback;
  effects.chorusStamps[effects.chorusWrite] = effects.generation;
  effects.chorusWrite = (effects.chorusWrite + 1U) % effectBufferFrames;
  const auto chorusRate = 0.1F + normalizedParameter(globals.chorus.rate) * 1.9F;
  effects.chorusPhase += twoPi * chorusRate / static_cast<float>(sampleRate_);
  if (effects.chorusPhase >= twoPi) effects.chorusPhase -= twoPi;
  const auto chorusReturn = normalizedParameter(globals.chorus.level) * 0.45F;
  const auto chorusLeft = chorusWetLeft * chorusReturn;
  const auto chorusRight = chorusWetRight * chorusReturn;
  left += chorusLeft;
  right += chorusRight;
  reverbInputLeft += chorusLeft * normalizedParameter(globals.chorus.sendToReverb);
  reverbInputRight += chorusRight * normalizedParameter(globals.chorus.sendToReverb);
  delayInputLeft += chorusLeft * normalizedParameter(globals.chorus.sendToDelay);
  delayInputRight += chorusRight * normalizedParameter(globals.chorus.sendToDelay);

  const auto delayFrames = std::clamp(
      static_cast<std::size_t>(sampleRate_ *
          (0.12 + static_cast<double>(normalizedParameter(
                       globals.delay.timeCenter)) * 0.5)),
      std::size_t{1U}, effectBufferFrames - 1U);
  const auto delayWetLeft = readDelay(
      effects.delayLeft, effects.delayStamps, effects.generation,
      effects.delayWrite, delayFrames);
  const auto delayWetRight = readDelay(
      effects.delayRight, effects.delayStamps, effects.generation,
      effects.delayWrite, delayFrames);
  const auto delayFeedback = normalizedParameter(globals.delay.feedback) * 0.65F;
  effects.delayLeft[effects.delayWrite] =
      delayInputLeft + delayWetRight * delayFeedback;
  effects.delayRight[effects.delayWrite] =
      delayInputRight + delayWetLeft * delayFeedback;
  effects.delayStamps[effects.delayWrite] = effects.generation;
  effects.delayWrite = (effects.delayWrite + 1U) % effectBufferFrames;
  const auto delayReturn = normalizedParameter(globals.delay.level) *
                           normalizedParameter(globals.delay.levelCenter) * 0.4F;
  const auto delayLeft = delayWetLeft * delayReturn;
  const auto delayRight = delayWetRight * delayReturn;
  left += delayLeft;
  right += delayRight;
  reverbInputLeft += delayLeft * normalizedParameter(globals.delay.sendToReverb);
  reverbInputRight += delayRight * normalizedParameter(globals.delay.sendToReverb);

  const auto reverbTime = normalizedParameter(globals.reverb.time);
  const auto reverbDelayLeft = std::clamp(
      static_cast<std::size_t>(sampleRate_ * (0.028 + reverbTime * 0.027)),
      std::size_t{1U}, effectBufferFrames - 1U);
  const auto reverbDelayRight = std::clamp(
      static_cast<std::size_t>(static_cast<double>(reverbDelayLeft) * 1.113),
      std::size_t{1U}, effectBufferFrames - 1U);
  const auto reverbWetLeft = readDelay(
      effects.reverbLeft, effects.reverbStamps, effects.generation,
      effects.reverbWrite, reverbDelayLeft);
  const auto reverbWetRight = readDelay(
      effects.reverbRight, effects.reverbStamps, effects.generation,
      effects.reverbWrite, reverbDelayRight);
  const auto damping = 0.18F +
      (1.0F - normalizedParameter(globals.reverb.preLowPassFilter)) * 0.12F;
  effects.reverbDampingLeft +=
      (reverbWetLeft - effects.reverbDampingLeft) * damping;
  effects.reverbDampingRight +=
      (reverbWetRight - effects.reverbDampingRight) * damping;
  const auto reverbFeedback = 0.55F + reverbTime * 0.32F;
  auto reverbWriteLeft = reverbInputLeft +
      effects.reverbDampingLeft * reverbFeedback * 0.82F +
      effects.reverbDampingRight * reverbFeedback * 0.12F;
  auto reverbWriteRight = reverbInputRight +
      effects.reverbDampingRight * reverbFeedback * 0.82F +
      effects.reverbDampingLeft * reverbFeedback * 0.12F;
  if (std::abs(reverbWriteLeft) < 1.0e-20F) reverbWriteLeft = 0.0F;
  if (std::abs(reverbWriteRight) < 1.0e-20F) reverbWriteRight = 0.0F;
  effects.reverbLeft[effects.reverbWrite] = reverbWriteLeft;
  effects.reverbRight[effects.reverbWrite] = reverbWriteRight;
  effects.reverbStamps[effects.reverbWrite] = effects.generation;
  effects.reverbWrite = (effects.reverbWrite + 1U) % effectBufferFrames;
  const auto reverbReturn = normalizedParameter(globals.reverb.level) * 0.3F;
  left += reverbWetLeft * reverbReturn;
  right += reverbWetRight * reverbReturn;
}

RenderStatus Sc88DryAlphaEngine::render(RenderBlock block) noexcept {
  if (sampleRate_ <= 0.0 || maximumBlockSize_ == 0U ||
      block.left.size() != block.right.size() ||
      block.left.size() > maximumBlockSize_)
    return RenderStatus::invalidBuffer;
  std::uint32_t previousOffset = 0U;
  bool first = true;
  for (const auto& event : block.events) {
    if (event.sampleOffset > block.left.size() ||
        (!first && event.sampleOffset < previousOffset))
      return RenderStatus::eventOrderViolation;
    if (event.type != EventType::midi1 || event.midiSize > event.midi.size())
      return RenderStatus::unsupportedEvent;
    previousOffset = event.sampleOffset;
    first = false;
  }

  std::size_t eventIndex = 0U;
  for (std::uint32_t frame = 0U; frame < block.left.size(); ++frame) {
    while (eventIndex < block.events.size() &&
           block.events[eventIndex].sampleOffset == frame)
      applyEvent(block.events[eventIndex++]);
    renderFrame(block.left[frame], block.right[frame]);
  }
  while (eventIndex < block.events.size()) applyEvent(block.events[eventIndex++]);
  return RenderStatus::ok;
}

void Sc88DryAlphaEngine::reset() noexcept {
  state_.reset(MidiResetMode::gs);
  sustain_.fill(false);
  for (auto& voice : voices_) voice = {};
  nextNoteId_ = 1U;
  nextStartOrder_ = 1U;
  voiceStealCount_ = 0U;
  resetEffects();
}

void Sc88DryAlphaEngine::resetEffects() noexcept {
  auto& effects = *effects_;
  ++effects.generation;
  if (effects.generation == 0U) {
    effects.chorusStamps.fill(0U);
    effects.delayStamps.fill(0U);
    effects.reverbStamps.fill(0U);
    effects.generation = 1U;
  }
  effects.chorusWrite = 0U;
  effects.delayWrite = 0U;
  effects.reverbWrite = 0U;
  effects.chorusPhase = 0.0F;
  effects.reverbDampingLeft = 0.0F;
  effects.reverbDampingRight = 0.0F;
}

std::size_t Sc88DryAlphaEngine::activeVoiceCount() const noexcept {
  return static_cast<std::size_t>(std::count_if(
      voices_.begin(), voices_.end(), [](const auto& voice) { return voice.active; }));
}

std::size_t Sc88DryAlphaEngine::patchCount(const GsToneMap toneMap) const noexcept {
  return static_cast<std::size_t>(std::count_if(
      patches_.begin(), patches_.end(),
      [toneMap](const auto& patch) { return patch.toneMap == toneMap; }));
}

} // namespace gehenna::adel::backends
