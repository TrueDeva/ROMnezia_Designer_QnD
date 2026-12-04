"""Prepare an opt-in deterministic SCVA pitch-LFO runtime in generated ADEL.

The upstream ADEL checkout remains read-only. This pass changes only QnD's
generated dependency sources; the feature is compiled out unless the dedicated
qualification option is enabled.
"""

from pathlib import Path


def _replace_once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    assert count == 1, f"SCVA pitch-LFO {label} anchor drift: {count}"
    return text.replace(old, new)


def _validate_voice_reset_before_lfo_initialization(source: str) -> None:
    reset = "    auto& voice = allocateVoice();\n    voice = {};"
    lfo_initialization = "voice.qndScvaLfo1State = qnd::scvaInitialPitchLfoState("
    assert source.count(reset) == 1, "SCVA pitch-LFO voice reset anchor drift"
    assert source.count(lfo_initialization) == 1, (
        "SCVA pitch-LFO note initialization anchor drift"
    )
    assert source.index(reset) < source.index(lfo_initialization), (
        "SCVA pitch-LFO state must be cleared before a reused voice is initialized"
    )


def _guard_prepared_layout(header: str, source: str) -> tuple[str, str]:
    """Upgrade prior prepared output and keep the option-dependent ABI aligned."""
    option = "#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)"
    patch_bytes = """  // Raw SCCore melodic tone-common LFO1 bytes 0x0e..0x15; retained only
  // for the opt-in deterministic pitch-LFO candidate.
  std::array<std::uint8_t, 8> qndScvaLfo1ToneCommonBytes{};"""
    legacy_patch_bytes = """  // Raw SCCore melodic tone-common LFO1 bytes 0x0e..0x15; this is
  // retained identity data only, not an interpreted DSP recipe.
  std::array<std::uint8_t, 8> qndScvaLfo1ToneCommonBytes{};"""
    guarded_patch_bytes = f"{option}\n{patch_bytes}\n#endif"
    if guarded_patch_bytes not in header:
        if patch_bytes in header:
            header = _replace_once(
                header, patch_bytes, guarded_patch_bytes,
                "prepared tone-common metadata guard",
            )
        elif legacy_patch_bytes in header:
            header = _replace_once(
                header, legacy_patch_bytes, guarded_patch_bytes,
                "legacy tone-common metadata guard",
            )
        else:
            header = _replace_once(
                header, "struct Sc88DryAlphaPatch {\n",
                "struct Sc88DryAlphaPatch {\n" + guarded_patch_bytes + "\n",
                "prepared tone-common metadata insertion",
            )

    fields = """    // QnD-only SCVA pitch-LFO qualification state. LFO1's tone-common phase,
    // rate, delay and fade are cloned per partial; all partials for a note
    // start together and advance on the same sample-clocked 100 Hz ticks.
    double qndScvaBasePitchRatio{1.0};
    double qndScvaLfoSampleAccumulator{};
    std::int32_t qndScvaPitchLfoMilliSemitones{};
    std::int32_t qndScvaLfo1WaveValue{};
    qnd::ScvaPitchLfoConfig qndScvaLfo1Config{};
    qnd::ScvaPitchLfoConfig qndScvaLfo2Config{};
    qnd::ScvaPitchLfoState qndScvaLfo1State{};
    qnd::ScvaPitchLfoState qndScvaLfo2State{};
    bool qndScvaPitchLfoEnabled{};"""
    if f"{option}\n{fields}" not in header:
        header = _replace_once(
            header, fields, f"{option}\n{fields}\n#endif",
            "prepared voice-state guard",
        )

    declaration = "  void advanceScvaPitchLfos() noexcept;"
    guarded_declaration = f"{option}\n{declaration}\n#endif"
    if guarded_declaration not in header:
        header = _replace_once(
            header, declaration, guarded_declaration,
            "prepared scheduler declaration guard",
        )

    function = "void Sc88DryAlphaEngine::advanceScvaPitchLfos() noexcept {"
    guarded_function = f"{option}\n{function}"
    if guarded_function not in source:
        source = _replace_once(
            source, function, guarded_function,
            "prepared scheduler definition guard",
        )
    render_anchor = "\nvoid Sc88DryAlphaEngine::renderFrame(float& left, float& right) noexcept {"
    assert source.count(render_anchor) == 1, "SCVA pitch-LFO render anchor drift"
    before_render = source[:source.index(render_anchor)]
    if not before_render.rstrip().endswith("#endif"):
        assert before_render.rstrip().endswith("}"), "SCVA pitch-LFO scheduler end anchor drift"
        source = before_render.rstrip() + "\n#endif\n" + source[len(before_render):]
    return header, source


def prepare_sources(header: str, source: str) -> tuple[str, str]:
    prepared_marker = "qndScvaLfoSampleAccumulator"
    if prepared_marker in header and "qnd::scvaPitchLfoAdvance" in source:
        _validate_voice_reset_before_lfo_initialization(source)
        return _guard_prepared_layout(header, source)
    assert prepared_marker not in header and "qnd::scvaPitchLfoAdvance" not in source, (
        "SCVA pitch-LFO preparation is only partially present"
    )

    header = _replace_once(
        header,
        "struct Sc88DryAlphaPatch {\n",
        "struct Sc88DryAlphaPatch {\n"
        "#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)\n"
        "  // Raw SCCore melodic tone-common LFO1 bytes 0x0e..0x15; retained only\n"
        "  // for the opt-in deterministic pitch-LFO candidate.\n"
        "  std::array<std::uint8_t, 8> qndScvaLfo1ToneCommonBytes{};\n"
        "#endif\n",
        "tone-common metadata",
    )
    header = _replace_once(
        header,
        "    bool keyReleased{};\n    bool active{};",
        """    bool keyReleased{};
#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)
    // QnD-only SCVA pitch-LFO qualification state. LFO1's tone-common phase,
    // rate, delay and fade are cloned per partial; all partials for a note
    // start together and advance on the same sample-clocked 100 Hz ticks.
    double qndScvaBasePitchRatio{1.0};
    double qndScvaLfoSampleAccumulator{};
    std::int32_t qndScvaPitchLfoMilliSemitones{};
    std::int32_t qndScvaLfo1WaveValue{};
    qnd::ScvaPitchLfoConfig qndScvaLfo1Config{};
    qnd::ScvaPitchLfoConfig qndScvaLfo2Config{};
    qnd::ScvaPitchLfoState qndScvaLfo1State{};
    qnd::ScvaPitchLfoState qndScvaLfo2State{};
    bool qndScvaPitchLfoEnabled{};
#endif
    bool active{};""",
        "voice state",
    )
    header = _replace_once(
        header,
        "  void renderFrame(float& left, float& right) noexcept;",
        "  void renderFrame(float& left, float& right) noexcept;\n"
        "#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)\n"
        "  void advanceScvaPitchLfos() noexcept;\n"
        "#endif",
        "render declaration",
    )

    source = _replace_once(
        source,
        "    voice.wave.setDynamicPitchRatio(std::exp2(semitones / 12.0));\n"
        "  }\n}\n\nvoid Sc88DryAlphaEngine::releaseNote(",
        """#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)
    voice.qndScvaBasePitchRatio = std::exp2(semitones / 12.0);
    voice.wave.setDynamicPitchRatio(voice.qndScvaBasePitchRatio *
        std::exp2(static_cast<double>(voice.qndScvaPitchLfoMilliSemitones) / 12000.0));
#else
    voice.wave.setDynamicPitchRatio(std::exp2(semitones / 12.0));
#endif
  }
}

void Sc88DryAlphaEngine::releaseNote(""",
        "pitch refresh",
    )

    source = _replace_once(
        source,
        "    voice.partialPitchKeyFollowQ14 = partial.forensics.rawPitchKeyFollow;\n"
        "    voice.active = true;",
        """    voice.partialPitchKeyFollowQ14 = partial.forensics.rawPitchKeyFollow;
#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)
    if (drum == nullptr && partial.source == Sc88DryAlphaSource::sccoreReference &&
        referenceTables_ != nullptr) {
      voice.qndScvaLfo1Config = qnd::scvaLfo1PitchConfig(
          referenceTables_->qndScva, patch->qndScvaLfo1ToneCommonBytes,
          partial.sccoreParameters);
      voice.qndScvaLfo2Config = qnd::scvaLfo2PitchConfig(
          referenceTables_->qndScva, partial.sccoreParameters);
      voice.qndScvaPitchLfoEnabled = voice.qndScvaLfo1Config.supported ||
          voice.qndScvaLfo2Config.supported;
      if (voice.qndScvaPitchLfoEnabled) {
        // The native LFO1 node is shared across this note's partials. A
        // byte-for-byte state clone per simultaneously admitted partial has
        // the same output while avoiding a mutable leader whose lifetime can
        // end before its siblings. Tone-common timing and note-on are shared.
        if (voice.qndScvaLfo1Config.supported) {
          voice.qndScvaLfo1State = qnd::scvaInitialPitchLfoState(
              voice.qndScvaLfo1Config);
          voice.qndScvaLfo1WaveValue = qnd::scvaPitchLfoAdvance(
              referenceTables_->qndScva, voice.qndScvaLfo1Config,
              voice.qndScvaLfo1State);
        }
        if (voice.qndScvaLfo2Config.supported) {
          voice.qndScvaLfo2State = qnd::scvaInitialPitchLfoState(
              voice.qndScvaLfo2Config);
          (void)qnd::scvaPitchLfoNext(referenceTables_->qndScva,
              voice.qndScvaLfo2Config, voice.qndScvaLfo2State);
        }
      }
    }
#endif
    voice.active = true;""",
        "note initialization",
    )

    source = _replace_once(
        source,
        "    const auto semitones = sc88GsPitchOffsetSemitones(\n"
        "        part, state_.global(0), toneNote, voice.partialPitchKeyFollowQ14);\n"
        "    voice.wave.setDynamicPitchRatio(std::exp2(semitones / 12.0));",
        """    const auto semitones = sc88GsPitchOffsetSemitones(
        part, state_.global(0), toneNote, voice.partialPitchKeyFollowQ14);
#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)
    voice.qndScvaBasePitchRatio = std::exp2(semitones / 12.0);
    voice.wave.setDynamicPitchRatio(voice.qndScvaBasePitchRatio *
        std::exp2(static_cast<double>(voice.qndScvaPitchLfoMilliSemitones) / 12000.0));
#else
    voice.wave.setDynamicPitchRatio(std::exp2(semitones / 12.0));
#endif""",
        "note-on pitch",
    )

    advance_method = """
#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)
void Sc88DryAlphaEngine::advanceScvaPitchLfos() noexcept {
  if (referenceTables_ == nullptr || sampleRate_ <= 0.0) return;
  const auto& tables = referenceTables_->qndScva;
  for (auto& voice : voices_) {
    if (!voice.active || !voice.qndScvaPitchLfoEnabled) continue;
    // The 100 Hz phase accumulator is per cloned note node, not per host
    // block, so every partial remains aligned through block partitioning and
    // does not depend on which sibling happens to lead the voice array.
    if (!qnd::scvaPitchLfoSampleClockTick(
            sampleRate_, voice.qndScvaLfoSampleAccumulator)) continue;
    std::int32_t lfo1{};
    std::int32_t lfo2{};
    if (voice.qndScvaLfo1Config.supported) {
      voice.qndScvaLfo1WaveValue = qnd::scvaPitchLfoAdvance(
          tables, voice.qndScvaLfo1Config, voice.qndScvaLfo1State);
      lfo1 = qnd::scvaPitchLfoApplyDepth(
          voice.qndScvaLfo1Config, voice.qndScvaLfo1State,
          voice.qndScvaLfo1WaveValue);
    }
    if (voice.qndScvaLfo2Config.supported) {
      lfo2 = qnd::scvaPitchLfoNext(
          tables, voice.qndScvaLfo2Config, voice.qndScvaLfo2State);
    }
    voice.qndScvaPitchLfoMilliSemitones = lfo1 + lfo2;
    voice.wave.setDynamicPitchRatio(voice.qndScvaBasePitchRatio *
        std::exp2(static_cast<double>(voice.qndScvaPitchLfoMilliSemitones) /
                  12000.0));
  }
}
#endif
"""
    source = _replace_once(
        source,
        "void Sc88DryAlphaEngine::renderFrame(float& left, float& right) noexcept {",
        advance_method + "\nvoid Sc88DryAlphaEngine::renderFrame(float& left, float& right) noexcept {",
        "runtime implementation",
    )
    source = _replace_once(
        source,
        "  right += reverbWetRight * reverbReturn;\n}",
        "  right += reverbWetRight * reverbReturn;\n"
        "#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)\n"
        "  advanceScvaPitchLfos();\n"
        "#endif\n}",
        "sample scheduler",
    )

    _validate_voice_reset_before_lfo_initialization(source)
    return header, source


def prepare_sccore_source(source: str) -> str:
    """Capture SCCore tone-common bytes beside the SCCore tone-record decode."""
    guarded_block = """#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)
        if (!drumTone) {
          for (std::size_t index = 0U;
               index < patch.qndScvaLfo1ToneCommonBytes.size(); ++index)
            patch.qndScvaLfo1ToneCommonBytes[index] = byteAt(
                image, toneRecord + 0x0eU + index);
        }
#endif"""
    if guarded_block in source:
        return source
    assert "qndScvaLfo1ToneCommonBytes" not in source, (
        "SCVA pitch-LFO SCCore extraction is only partially present"
    )
    anchor = (
        "        patch.program = static_cast<std::uint8_t>(program);\n"
        "        std::size_t preparedNotes{};"
    )
    replacement = (
        "        patch.program = static_cast<std::uint8_t>(program);\n"
        f"{guarded_block}\n"
        "        std::size_t preparedNotes{};"
    )
    return _replace_once(source, anchor, replacement,
                         "SCCore tone-common extraction")


def prepare(out: Path) -> None:
    header_path = out / "include/gehenna/adel/backends/sc88_realtime.h"
    source_path = out / "sc88_realtime.cpp"
    sccore_path = out / "sccore_reference.cpp"
    original_header = header_path.read_text(encoding="utf-8")
    original_source = source_path.read_text(encoding="utf-8")
    original_sccore = sccore_path.read_text(encoding="utf-8")
    header, source = prepare_sources(original_header, original_source)
    sccore = prepare_sccore_source(original_sccore)
    # Validate every source anchor before any generated file is rewritten.
    if header != original_header:
        header_path.write_text(header, encoding="utf-8")
    if source != original_source:
        source_path.write_text(source, encoding="utf-8")
    if sccore != original_sccore:
        sccore_path.write_text(sccore, encoding="utf-8")
