namespace {

template <class T>
void clearSnapshotGap(T& fields, std::size_t begin, std::size_t end) noexcept {
  auto bytes = std::as_writable_bytes(std::span{&fields, 1});
  std::fill(bytes.begin() + begin, bytes.begin() + end, std::byte{});
}

// Whole-struct assignment can copy padding from the voice's runtime stack.
// Zero the gaps after the copies so the existing wire layout stays stable.
template <class VoiceState>
void clearVoiceSnapshotPadding(VoiceState& voice) noexcept {
  using Source = Vsc32TvfSourceContract;
  clearSnapshotGap(voice.tvf, offsetof(Source, levelSources) + sizeof(Source::levelSources),
                   offsetof(Source, levelFloats));
  clearSnapshotGap(voice.tvf, offsetof(Source, lfoFadeSource) + sizeof(Source::lfoFadeSource),
                   sizeof(Source));

  using Envelope = Vsc32TvfEnvelopeState;
  clearSnapshotGap(voice.tvfEnvelopeState, offsetof(Envelope, durations) + sizeof(Envelope::durations),
                   offsetof(Envelope, targets));
  clearSnapshotGap(voice.tvfEnvelopeState, offsetof(Envelope, stageIndex) + sizeof(Envelope::stageIndex),
                   offsetof(Envelope, stageCounter));
  clearSnapshotGap(voice.tvfEnvelopeState, offsetof(Envelope, completion) + sizeof(Envelope::completion),
                   sizeof(Envelope));

  using Ramp = Vsc32NativeTvfCoefficientRampState;
  clearSnapshotGap(voice.tvfCoefficient, offsetof(Ramp, outputSelector) + sizeof(Ramp::outputSelector),
                   offsetof(Ramp, cutoffHz));

  using Parameters = Vsc32NativeTvfPackedParameters;
  clearSnapshotGap(voice.tvfPackedParameters,
                   offsetof(Parameters, selectResonantOutput) + sizeof(Parameters::selectResonantOutput),
                   sizeof(Parameters));

  using Lane = Vsc32NativeD4E10LaneState;
  clearSnapshotGap(voice.tvfD4E10Lane, offsetof(Lane, outputSelector) + sizeof(Lane::outputSelector),
                   sizeof(Lane));

  using Lfo = Vsc32NativeLfoState;
  clearSnapshotGap(voice.lfo, offsetof(Lfo, updateCounter) + sizeof(Lfo::updateCounter),
                   offsetof(Lfo, phase));
}

void clearControllerSnapshotPadding(Vsc32ControllerState& state) noexcept {
  using Controller = Vsc32ControllerState;
  clearSnapshotGap(state, offsetof(Controller, receiveRpn) + sizeof(Controller::receiveRpn),
                   sizeof(Controller));
}

void clearGsSnapshotPadding(GsDeviceStateSnapshot& state) noexcept {
  using Snapshot = GsDeviceStateSnapshot;
  clearSnapshotGap(state, offsetof(Snapshot, system) + sizeof(Snapshot::system),
                   offsetof(Snapshot, diagnostics));
}

} // namespace
