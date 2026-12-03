"""Prepare the evidence-bounded SCVA CC1 pitch-modulation path in generated ADEL."""

from pathlib import Path


def _replace_once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    assert count == 1, f"SCVA CC1 {label} anchor drift: {count}"
    return text.replace(old, new)


def prepare_gs_receive_modulation(source: str) -> str:
    """Honor the GS per-part receive-modulation switch in the shared reducer."""
    cc1_guard = "case 1:\n        if (partState.receiveModulation) {\n"
    if cc1_guard not in source:
        source = _replace_once(
            source,
            "case 1: partState.modulation = value; changed = true; break;",
            "case 1:\n"
            "        if (partState.receiveModulation) {\n"
            "          partState.modulation = value;\n"
            "          changed = true;\n"
            "        }\n"
            "        break;",
            "CC1 receive gate",
        )
    gate_case = "case 0x0b: partState.receiveModulation = value != 0; break;"
    if gate_case not in source:
        source = _replace_once(
            source,
            "case 0x06: partState.receiveControlChange = value != 0; break;",
            "case 0x06: partState.receiveControlChange = value != 0; break;\n"
            "      " + gate_case,
            "GS receive-modulation parameter",
        )
    return source


def prepare_sc88_sysex_dispatch(source: str) -> str:
    """Deliver GS DT1 events to the state reducer used by SCVA dry rendering."""
    sysex_dispatch = """  if (event.type == EventType::sysex) {
    const auto applied = state_.applySysEx(event.sysex);
    if (applied == MidiApplyResult::reset) {
      for (auto& voice : voices_) voice = {};
      sustain_.fill(false);
      resetEffects();
    }
    return;
  }
"""
    if sysex_dispatch not in source:
        source = _replace_once(
            source,
            "void Sc88DryAlphaEngine::applyEvent(const RenderEvent& event) noexcept {\n"
            "  if (event.type != EventType::midi1 || event.midiSize < 1U) return;",
            "void Sc88DryAlphaEngine::applyEvent(const RenderEvent& event) noexcept {\n"
            + sysex_dispatch
            + "  if (event.type != EventType::midi1 || event.midiSize < 1U) return;",
            "SCVA GS DT1 event dispatch",
        )
    reset_gate = "    if (applied == MidiApplyResult::reset) {\n"
    if reset_gate + "      qndScvaSampleClock_ = 0U;\n" not in source:
        source = _replace_once(
            source,
            reset_gate,
            reset_gate + "      qndScvaSampleClock_ = 0U;\n",
            "sample clock GS reset",
        )
    return source


def prepare_sc88_sysex_validation(source: str) -> str:
    validation = """    if ((event.type != EventType::midi1 &&
         event.type != EventType::sysex) ||
        (event.type == EventType::midi1 && event.midiSize > event.midi.size()) ||
        (event.type == EventType::sysex && event.sysex.empty()))
      return RenderStatus::unsupportedEvent;"""
    if validation not in source:
        source = _replace_once(
            source,
            "    if (event.type != EventType::midi1 || event.midiSize > event.midi.size())\n"
            "      return RenderStatus::unsupportedEvent;",
            validation,
            "GS DT1 render-event validation",
        )
    return source


def prepare_sources(header: str, source: str) -> tuple[str, str]:
    patch_rate_field = "  // SCCore tone-common LFO1 rate selector used by the measured CC1 rate path.\n  std::uint16_t qndScvaCc1Lfo1RateIndex{0xffffU};"
    patch_tone_field = "  // SCCore tone identity for CC1 baseline eligibility and evidence-gated depth profiles.\n  std::uint16_t qndScvaCc1ToneIndex{0xffffU};"
    if patch_rate_field not in header:
        header = _replace_once(
            header,
            "struct Sc88DryAlphaPatch {\n",
            "struct Sc88DryAlphaPatch {\n" + patch_rate_field + "\n",
            "tone-common rate selector",
        )
    if patch_tone_field not in header:
        header = _replace_once(
            header,
            patch_rate_field + "\n",
            patch_rate_field + "\n" + patch_tone_field + "\n",
            "tone identity for bounded CC1 depth profiles",
        )

    voice_fields = """    double qndCc1BasePitchRatio{1.0};
    double qndScvaCc1Phase{};
    double qndScvaCc1RateHz{};
    double qndScvaCc1HeldSemitones{};
    std::uint64_t qndScvaCc1AgeFrames{};
    std::uint64_t qndScvaCc1LastControlTick{};
    std::uint8_t qndScvaCc1LatchedModulation{};
    std::uint16_t qndScvaCc1ToneIndex{0xffffU};
    bool qndScvaCc1Eligible{};
    bool qndScvaCc1ControlTickValid{};
    bool qndScvaCc1SampleRootKey{};"""
    if voice_fields not in header:
        header = _replace_once(
            header,
            "    float qndDrumGain=1;",
            "    float qndDrumGain=1;\n" + voice_fields,
            "voice state",
        )

    sample_root_field = "    std::uint8_t qndScvaCc1SampleWaveRootKey{0xffU};"
    if sample_root_field not in header:
        header = _replace_once(
            header,
            "    bool qndScvaCc1SampleRootKey{};",
            "    bool qndScvaCc1SampleRootKey{};\n" + sample_root_field,
            "sample-wave root identity for bounded CC1 profile",
        )

    sample_clock_field = "  std::uint64_t qndScvaSampleClock_{};"
    if sample_clock_field not in header:
        header = _replace_once(
            header,
            "  double sampleRate_{};\n",
            "  double sampleRate_{};\n" + sample_clock_field + "\n",
            "sample clock state",
        )

    header = _replace_once(
        header,
        "  void refreshPitch(std::uint8_t channel) noexcept;",
        "  void refreshPitch(std::uint8_t channel) noexcept;\n"
        "  void advanceScvaCc1Pitch() noexcept;",
        "method declaration",
    ) if "  void advanceScvaCc1Pitch() noexcept;" not in header else header

    # Keep the base pitch independently available whether the optional native
    # factory-LFO candidate is compiled in or not.
    candidate_base = "voice.qndScvaBasePitchRatio = std::exp2(semitones / 12.0);"
    candidate_alias = "voice.qndCc1BasePitchRatio = voice.qndScvaBasePitchRatio;"
    if candidate_base in source:
        if candidate_alias not in source:
            source = source.replace(
                candidate_base,
                candidate_base + "\n    " + candidate_alias,
            )
        assert source.count(candidate_alias) == 2
    else:
        ratio = "voice.wave.setDynamicPitchRatio(std::exp2(semitones / 12.0));"
        if ratio in source:
            assert source.count(ratio) == 2, "SCVA CC1 base-pitch assignment anchors drifted"
            source = source.replace(
                ratio,
                "voice.qndCc1BasePitchRatio = std::exp2(semitones / 12.0);\n"
                "    voice.wave.setDynamicPitchRatio(voice.qndCc1BasePitchRatio);",
            )
        else:
            assert source.count(
                "voice.qndCc1BasePitchRatio = std::exp2(semitones / 12.0);"
            ) == 2, "SCVA CC1 prepared base-pitch anchors drifted"

    reset = "    auto& voice = allocateVoice();\n    voice = {};"
    if "voice.qndScvaCc1Eligible = !drum &&" not in source:
        source = _replace_once(
            source,
            reset,
            reset + "\n    voice.qndScvaCc1Eligible = !drum &&\n"
            "        partial.source == Sc88DryAlphaSource::sccoreReference;",
            "SCVA source gate",
        )

    phase_seed = """    voice.qndScvaCc1RateHz = referenceTables_ != nullptr
        ? qnd::scvaCc1Lfo1RateHz(referenceTables_->qndScva,
                                patch->qndScvaCc1Lfo1RateIndex)
        : 0.0;
    voice.qndScvaCc1ToneIndex = patch->qndScvaCc1ToneIndex;
    voice.qndScvaCc1Eligible = voice.qndScvaCc1Eligible &&
        qnd::scvaCc1ToneQualified(voice.qndScvaCc1ToneIndex) &&
        std::isfinite(voice.qndScvaCc1RateHz) && voice.qndScvaCc1RateHz > 0.0;
    voice.qndScvaCc1SampleRootKey = voice.qndScvaCc1Eligible &&
        data1 == qndWave(binding.waveIndex).rootKey;
    voice.qndScvaCc1SampleWaveRootKey =
        qndWave(binding.waveIndex).rootKey;
    const auto qndCc1SignedTickOffset =
        qnd::scvaCc1PhaseEpochOffsetFrames(sampleRate_, qndScvaSampleClock_);
    constexpr double qndScvaCc1StartupOffsetSeconds = 0.0143;
    voice.qndScvaCc1Phase = -6.283185307179586476925286766559 *
        voice.qndScvaCc1RateHz * qndScvaCc1StartupOffsetSeconds +
        (6.283185307179586476925286766559 * voice.qndScvaCc1RateHz *
         static_cast<double>(qndCc1SignedTickOffset)) / sampleRate_;"""
    legacy_phase_epoch = """    const auto qndCc1TickOffset =
        static_cast<std::int64_t>(qndScvaSampleClock_ % 480U);
    const auto qndCc1SignedTickOffset = qndCc1TickOffset >= 360
        ? qndCc1TickOffset - 480 : qndCc1TickOffset;"""
    phase_epoch_lookup = """    const auto qndCc1SignedTickOffset =
        qnd::scvaCc1PhaseEpochOffsetFrames(sampleRate_, qndScvaSampleClock_);"""
    if legacy_phase_epoch in source:
        source = _replace_once(
            source,
            legacy_phase_epoch,
            phase_epoch_lookup,
            "sample-rate-aware 100 Hz phase epoch",
        )
    elif phase_epoch_lookup not in source:
        if "const auto qndCc1TickOffset =" in source:
            raise AssertionError("SCVA CC1 phase epoch anchor drift")
        source = _replace_once(
            source,
            "    voice.qndScvaCc1Eligible = !drum &&\n"
            "        partial.source == Sc88DryAlphaSource::sccoreReference;",
            "    voice.qndScvaCc1Eligible = !drum &&\n"
            "        partial.source == Sc88DryAlphaSource::sccoreReference;\n"
            + phase_seed,
            "per-voice native 100 Hz phase epoch",
        )

    sample_root_assignment = (
        "    voice.qndScvaCc1SampleWaveRootKey =\n"
        "        qndWave(binding.waveIndex).rootKey;"
    )
    if sample_root_assignment not in source:
        source = _replace_once(
            source,
            "    voice.qndScvaCc1SampleRootKey = voice.qndScvaCc1Eligible &&\n"
            "        data1 == qndWave(binding.waveIndex).rootKey;",
            "    voice.qndScvaCc1SampleRootKey = voice.qndScvaCc1Eligible &&\n"
            "        data1 == qndWave(binding.waveIndex).rootKey;\n" +
            sample_root_assignment,
            "selected sample-wave root identity",
        )

    old_cc1_mapping_call = (
        "        voice.qndScvaCc1SampleRootKey, voice.qndScvaCc1ToneIndex);"
    )
    new_cc1_mapping_call = (
        "        voice.qndScvaCc1SampleRootKey, voice.qndScvaCc1ToneIndex,\n"
        "        voice.qndScvaCc1SampleWaveRootKey, voice.note);"
    )
    if old_cc1_mapping_call in source:
        source = _replace_once(
            source,
            old_cc1_mapping_call,
            new_cc1_mapping_call,
            "sample-wave root identity CC1 mapping input",
        )
    elif "void Sc88DryAlphaEngine::advanceScvaCc1Pitch() noexcept {" in source:
        assert "voice.qndScvaCc1SampleWaveRootKey, voice.note);" in source, (
            "SCVA CC1 sample-wave root and MIDI-note mapping anchor drift"
        )

    sample_clock_advance = "    renderFrame(block.left[frame], block.right[frame]);\n"
    if "    ++qndScvaSampleClock_;\n" not in source:
        source = _replace_once(
            source,
            sample_clock_advance,
            sample_clock_advance + "    ++qndScvaSampleClock_;\n",
            "sample clock advancement",
        )

    reset_clock = "void Sc88DryAlphaEngine::reset() noexcept {\n"
    if reset_clock + "  qndScvaSampleClock_ = 0U;\n" not in source:
        source = _replace_once(
            source,
            reset_clock,
            reset_clock + "  qndScvaSampleClock_ = 0U;\n",
            "sample clock reset",
        )

    function = """void Sc88DryAlphaEngine::advanceScvaCc1Pitch() noexcept {
  if (!std::isfinite(sampleRate_) || sampleRate_ <= 0.0) return;
  constexpr double twoPi = 6.283185307179586476925286766559;
  for (auto& voice : voices_) {
    if (!voice.active || !voice.qndScvaCc1Eligible) continue;
    const auto& part = state_.part(0, voice.channel);
    const auto controlTick = qnd::scvaCc1ControlTickIndex(
        sampleRate_, voice.qndScvaCc1AgeFrames);
    if (!voice.qndScvaCc1ControlTickValid ||
        voice.qndScvaCc1LastControlTick != controlTick) {
      voice.qndScvaCc1LatchedModulation = part.modulation;
      voice.qndScvaCc1LastControlTick = controlTick;
      voice.qndScvaCc1ControlTickValid = true;
    }
    // The wheel value is latched at the native 100 Hz control cadence, but
    // holding the already-computed sine value for the full tick adds a
    // half-tick phase lag. Advance the oscillator at the host sample rate and
    // evaluate the held CC1 depth for each rendered sample.
    double semitones = qnd::scvaCc1PitchModulationSemitones(
        voice.qndScvaCc1LatchedModulation, voice.qndScvaCc1Phase,
        voice.qndScvaCc1SampleRootKey, voice.qndScvaCc1ToneIndex,
        voice.qndScvaCc1SampleWaveRootKey, voice.note);
#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)
    semitones += static_cast<double>(voice.qndScvaPitchLfoMilliSemitones) / 1000.0;
#endif
    voice.qndScvaCc1HeldSemitones = semitones;
    voice.wave.setDynamicPitchRatio(voice.qndCc1BasePitchRatio *
        std::exp2(voice.qndScvaCc1HeldSemitones / 12.0));
    voice.qndScvaCc1Phase += twoPi * voice.qndScvaCc1RateHz / sampleRate_;
    if (voice.qndScvaCc1Phase >= twoPi)
      voice.qndScvaCc1Phase -= twoPi;
    ++voice.qndScvaCc1AgeFrames;
  }
}

"""
    if "void Sc88DryAlphaEngine::advanceScvaCc1Pitch() noexcept {" not in source:
        source = _replace_once(
            source,
            "void Sc88DryAlphaEngine::renderFrame(float& left, float& right) noexcept {",
            function + "void Sc88DryAlphaEngine::renderFrame(float& left, float& right) noexcept {",
            "runtime function",
        )
    render_start = "void Sc88DryAlphaEngine::renderFrame(float& left, float& right) noexcept {\n"
    if "  advanceScvaCc1Pitch();\n" not in source:
        lfo_update = "  advanceScvaPitchLfos();\n"
        if lfo_update in source:
            source = _replace_once(
                source,
                lfo_update,
                lfo_update + "  advanceScvaCc1Pitch();\n",
                "factory-LFO/CC1 composition order",
            )
        else:
            source = _replace_once(
                source,
                render_start,
                render_start + "  advanceScvaCc1Pitch();\n",
                "per-frame pitch update",
            )
    return header, source


def prepare_sccore_source(source: str) -> str:
    """Retain the SCCore tone identity and LFO1 rate for bounded CC1 profiles."""
    block = """        if (!drumTone) {
          patch.qndScvaCc1ToneIndex = static_cast<std::uint16_t>(
              (toneRecord - toneOffset) / toneStride);
          patch.qndScvaCc1Lfo1RateIndex = static_cast<std::uint16_t>(
              byteAt(image, toneRecord + 0x10U) |
              (static_cast<std::uint16_t>(byteAt(image, toneRecord + 0x11U)) << 8U));
        }"""
    if block in source:
        return source
    previous_block = """        if (!drumTone) {
          patch.qndScvaCc1Lfo1RateIndex = static_cast<std::uint16_t>(
              byteAt(image, toneRecord + 0x10U) |
              (static_cast<std::uint16_t>(byteAt(image, toneRecord + 0x11U)) << 8U));
        }"""
    if previous_block in source:
        return source.replace(previous_block, block)
    assert "qndScvaCc1Lfo1RateIndex" not in source, (
        "SCVA CC1 tone-rate extraction is only partially present"
    )
    return _replace_once(
        source,
        "        std::size_t preparedNotes{};",
        block + "\n        std::size_t preparedNotes{};",
        "SCCore tone-common CC1 rate extraction",
    )


def prepare(out: Path, shared_adel_root: Path) -> None:
    header_path = out / "include/gehenna/adel/backends/sc88_realtime.h"
    source_path = out / "sc88_realtime.cpp"
    sccore_path = out / "sccore_reference.cpp"
    header, source = prepare_sources(
        header_path.read_text(encoding="utf-8"),
        source_path.read_text(encoding="utf-8"),
    )
    if header_path.read_text(encoding="utf-8") != header:
        header_path.write_text(header, encoding="utf-8")
    if source_path.read_text(encoding="utf-8") != source:
        source_path.write_text(source, encoding="utf-8")

    source = prepare_sc88_sysex_dispatch(
        source_path.read_text(encoding="utf-8")
    )
    source = prepare_sc88_sysex_validation(source)
    if source_path.read_text(encoding="utf-8") != source:
        source_path.write_text(source, encoding="utf-8")

    sccore = prepare_sccore_source(sccore_path.read_text(encoding="utf-8"))
    if sccore_path.read_text(encoding="utf-8") != sccore:
        sccore_path.write_text(sccore, encoding="utf-8")

    midi_state_path = out / "adel/src/midi_state.cpp"
    midi_state = prepare_gs_receive_modulation(
        (shared_adel_root / "src/midi_state.cpp").read_text(encoding="utf-8")
    )
    midi_state_path.parent.mkdir(parents=True, exist_ok=True)
    if not midi_state_path.exists() or midi_state_path.read_text(encoding="utf-8") != midi_state:
        midi_state_path.write_text(midi_state, encoding="utf-8")
