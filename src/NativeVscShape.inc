void Vsc32DryEngine::setDesignerShape(const std::array<float, 8U>& input) noexcept {
  std::array<float, 8U> next{};
  for (std::size_t i = 0; i < 7U; ++i)
    next[i] = std::isfinite(input[i]) ? std::clamp(input[i], -1.0F, 1.0F) : 0.0F;
  if (next == designerShape_) return;
  for (auto& voice : voices_) {
    if (!voice.active || !voice.bank) continue;
    const auto voiceNext = designerEligibleShape(unsigned(voice.bank->profile),
        voice.toneIndex,voice.drumVoice ? 2U : voice.partialIndex,next);
    const auto voicePrevious = designerEligibleShape(unsigned(voice.bank->profile),
        voice.toneIndex,voice.drumVoice ? 2U : voice.partialIndex,designerShape_);
    // Attack and decay latch at admission; only release retimes a live voice.
    if (voiceNext[2U] != voicePrevious[2U]) {
      auto s = voice.tva.snapshot();
      const auto oldDuration = s.parameters.durations[4U];
      const auto duration = designerDuration(voice.designerTvaOriginal[4U], voiceNext[2U]);
      s.parameters.durations[4U] = duration;
      const float denominator = static_cast<float>(std::max<unsigned>(1U, duration));
      s.configuredLinearSteps[4U] = -s.parameters.targets[4U] / denominator;
      s.configuredCurveScales[4U] = 1.0F / denominator;
      s.configuredCurveBases[4U] = -s.parameters.targets[4U];
      auto& r = s.runtime;
      if (r.stageIndex == 4U && !r.releaseGate && !r.completion) {
        const auto remaining = static_cast<std::uint16_t>(
            r.releaseDuration > r.stageCounter ? r.releaseDuration - r.stageCounter : 1U);
        r.releaseDuration = designerRemaining(remaining, oldDuration, duration);
        r.stageCounter = 0U;
        r.releaseStart = r.current;
        r.linearSteps[4U] = -r.current / static_cast<float>(r.releaseDuration);
        r.curveScales[4U] = 1.0F / static_cast<float>(r.releaseDuration);
        r.curveBases[4U] = -r.current;
      }
      voice.tva.restore(s);
    }
    if (voice.tvfEnvelopeEnabled && voiceNext[5U] != voicePrevious[5U]) {
      auto& s = voice.tvfEnvelopeState;
      const auto oldDuration = designerDuration(voice.designerTvfOriginal[4U], voicePrevious[5U]);
      const auto runningDuration = s.durations[4U];
      const auto duration = designerDuration(voice.designerTvfOriginal[4U], voiceNext[5U]);
      s.durations[4U] = duration;
      if (s.stageIndex == 4U && !s.completion) {
        const auto remaining = static_cast<std::uint16_t>(
            runningDuration > s.stageCounter ? runningDuration - s.stageCounter : 0U);
        // TVF zero release is valid, unlike TVA's minimum one tick.
        s.durations[4U] = duration == 0U ? 0U : designerRemaining(remaining, oldDuration, duration);
        s.stageCounter = 0U;
        s.linearSteps[4U] = s.durations[4U] == 0U ? 0.0F :
            (s.targets[5U] - s.current) / static_cast<float>(s.durations[4U]);
      } else {
        s.linearSteps[4U] = (s.targets[5U] - s.targets[4U]) /
            static_cast<float>(std::max<unsigned>(1U, duration));
      }
    }
  }
  designerShape_ = next;
}
