"""Build-local SCVA melodic steal guard; upstream sources remain read-only."""
from pathlib import Path

def prepare(out):
    path = Path(out) / 'sc88_realtime.cpp'
    text = path.read_text(encoding='utf-8')
    def replace(old, new, count=1):
        nonlocal text
        assert text.count(old) == count, ('SCVA abort source drift', old[:100], text.count(old))
        text = text.replace(old, new)

    replace('#include "ScvaDrums.h"', '#include "ScvaDrums.h"\n#include "ScvaVoiceAbort.h"')
    replace('struct Sc88DryAlphaEngine::EffectState {', '''struct Sc88DryAlphaEngine::EffectState {
  explicit EffectState(double sampleRate) : qndAbort(sampleRate) {}
  qnd::ScvaVoiceAbort qndAbort;
  struct QndAbortVoice {
    Sc88DryVoice wave;
    Sc88DryTvf filter;
    float gain{}, left{}, right{};
    unsigned channel{};
    std::size_t remaining{}, total{};
    float next() noexcept {
      if (remaining == 0) return 0.0f;
      --remaining;
      const auto fade = static_cast<float>(remaining) / static_cast<float>(total);
      const auto sample = wave.active() ? gain * filter.process(wave.renderNext()) * fade : 0.0f;
      if (!wave.active()) remaining = 0;
      return sample;
    }
  };
  // Four one-millisecond full-capacity batches can overlap a 4 ms abort.
  // Keep these continuations resident; admission must not pre-render a whole
  // fade merely because the second batch arrived. The active prefix below
  // keeps render work proportional to sounding aborts, not pool capacity.
  std::array<QndAbortVoice, sc88DryAlphaMaximumVoices * 4U> qndAbortVoices{};
  unsigned qndAbortActive{};
  std::array<bool, sc88DryAlphaMaximumVoices> qndAbortEligible{};
  std::array<bool, sc88DryAlphaMaximumVoices> qndAbortRendered{};''')
    replace('effects_(std::make_unique<EffectState>())',
            'effects_(std::make_unique<EffectState>(sampleRate))', 3)
    replace('  ++voiceStealCount_;\n  return *selected;', '''  // Keep the existing victim selection. This guard concerns the lifetime of
  // the discarded SCVA melodic voice only; kit chokes and other sources retain
  // their admitted behaviour. The copied source/filter own no mutable media.
  const auto qndVictim = static_cast<std::size_t>(selected - voices_.data());
  if (effects_->qndAbortEligible[qndVictim] && effects_->qndAbortRendered[qndVictim]) {
    auto& aborts = effects_->qndAbortVoices;
    auto slot = aborts.begin();
    if (effects_->qndAbortActive < aborts.size()) {
      slot += effects_->qndAbortActive++;
    } else {
      slot = std::min_element(aborts.begin(), aborts.end(),
          [](const auto& a, const auto& b) { return a.remaining < b.remaining; });
      // Pathological overlapping voice-limit bursts can exceed the reserve.
      // Finish only the oldest remaining continuation into the fixed ring;
      // never truncate it, restart its fade, or discard a pending replacement.
      effects_->qndAbort.accumulate(slot->channel, slot->left, slot->right,
          slot->remaining, [&]() noexcept { return slot->next(); });
    }
    slot->wave = selected->wave;
    slot->filter = selected->tvf;
    auto envelope = selected->tva;
    slot->gain = selected->qndDrumGain * envelope.process(1.0f);
    const auto& part = state_.part(0, selected->channel);
    const auto pan = std::clamp((static_cast<float>(part.pan) - 64.0f +
        static_cast<float>(selected->partialPan)) / 127.0f + .5f, 0.0f, 1.0f);
    constexpr float halfPi = 1.57079632679489661923F;
    slot->channel = selected->channel;
    slot->left = std::cos(pan * halfPi);
    slot->right = std::sin(pan * halfPi);
    slot->remaining = slot->total = effects_->qndAbort.frameCount();
  }
  ++voiceStealCount_;
  return *selected;''')
    replace('    auto& voice = allocateVoice();\n    voice = {};', '''    auto& voice = allocateVoice();
    voice = {};
    const auto qndSlot = static_cast<std::size_t>(&voice - voices_.data());
    effects_->qndAbortRendered[qndSlot] = false;
    effects_->qndAbortEligible[qndSlot] =
        !drum && partial.source == Sc88DryAlphaSource::sccoreReference;''')
    replace('  } else if (command == 0xb0U && data1 == 120U) {', '''  } else if (command == 0xb0U && data1 == 120U) {
    effects_->qndAbort.clear(channel);
    for (unsigned i = 0; i < effects_->qndAbortActive;) {
      auto& abort = effects_->qndAbortVoices[i];
      if (abort.channel == channel)
        abort = effects_->qndAbortVoices[--effects_->qndAbortActive];
      else ++i;
    }''')
    replace('    auto sample = voice.qndDrumGain * voice.tva.process(voice.tvf.process(voice.wave.renderNext()));', '''    effects_->qndAbortRendered[static_cast<std::size_t>(&voice - voices_.data())] = true;
    auto sample = voice.qndDrumGain * voice.tva.process(voice.tvf.process(voice.wave.renderNext()));''')
    replace('  auto& effects = *effects_;\n  const auto& globals = state_.global(0);', '''  auto& effects = *effects_;
  const auto qndMixAbort = [&](unsigned channel, float abortLeft, float abortRight) noexcept {
    const auto& part = state_.part(0, static_cast<std::uint8_t>(channel));
    const auto gain = static_cast<float>(part.volume) / 127.0f *
                      static_cast<float>(part.expression) / 127.0f;
    abortLeft *= gain; abortRight *= gain;
    left += abortLeft; right += abortRight;
    reverbInputLeft += abortLeft * normalizedParameter(part.reverbSend);
    reverbInputRight += abortRight * normalizedParameter(part.reverbSend);
    chorusInputLeft += abortLeft * normalizedParameter(part.chorusSend);
    chorusInputRight += abortRight * normalizedParameter(part.chorusSend);
    delayInputLeft += abortLeft * normalizedParameter(part.delaySend);
    delayInputRight += abortRight * normalizedParameter(part.delaySend);
  };
  for (unsigned i = 0; i < effects.qndAbortActive;) {
    auto& abort = effects.qndAbortVoices[i];
    const auto sample = abort.next();
    qndMixAbort(abort.channel, sample * abort.left, sample * abort.right);
    if (abort.remaining == 0)
      abort = effects.qndAbortVoices[--effects.qndAbortActive];
    else ++i;
  }
  effects.qndAbort.mix(qndMixAbort);
  const auto& globals = state_.global(0);''')
    replace('void Sc88DryAlphaEngine::resetEffects() noexcept {\n  auto& effects = *effects_;', '''void Sc88DryAlphaEngine::resetEffects() noexcept {
  auto& effects = *effects_;
  effects.qndAbort.reset();
  effects.qndAbortActive = 0;
  effects.qndAbortEligible.fill(false);
  effects.qndAbortRendered.fill(false);''')
    path.write_text(text, encoding='utf-8')

if __name__ == '__main__':
    import sys
    prepare(Path(sys.argv[1]))
