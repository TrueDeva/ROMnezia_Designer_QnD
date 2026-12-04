"""Prepare opt-in SCVA melodic TVA qualification modes in generated QnD code.

The default renderer remains unchanged. Qualification builds may compare the
combined candidate against timing-only, target-level-only, and native-envelope-
path-only ablations. TVF and drum routing stay owned by their existing paths.
"""

from pathlib import Path


def prepare(out: Path) -> None:
    header_path = out / "include/gehenna/adel/backends/sc88_realtime.h"
    header = header_path.read_text(encoding="utf-8")

    path = out / "sccore_reference.cpp"
    text = path.read_text(encoding="utf-8")

    candidate_marker = "QND_ENABLE_SCVA_MEL_TVA_CANDIDATE"
    if candidate_marker not in text:
        ignored_note = "    const std::uint8_t /*midiNote*/,\n"
        assert text.count(ignored_note) == 1, "SCVA melodic TVA note-parameter anchor drift"
        text = text.replace(
            ignored_note,
            "    const std::uint8_t midiNote,\n",
        )

        anchor = """  result.stageExponential[4] = (raw[0x62] & 0x80U) == 0U;
  return result;
"""
        candidate = """  result.stageExponential[4] = (raw[0x62] & 0x80U) == 0U;
#if defined(QND_ENABLE_SCVA_MEL_TVA_CANDIDATE) || \\
    defined(QND_ENABLE_SCVA_MEL_TVA_TIMING_ONLY) || \\
    defined(QND_ENABLE_SCVA_MEL_TVA_ENVELOPE_PATH_ONLY)
  const auto nativeTiming = qnd::scvaMelodicTvaTimingCandidate(
      tables.qndScva, raw, static_cast<int>(midiNote), levelByte);
  if (nativeTiming.valid) {
#if !defined(QND_ENABLE_SCVA_MEL_TVA_ENVELOPE_PATH_ONLY)
    result.stageSeconds = nativeTiming.stageSeconds;
#endif
#if !defined(QND_ENABLE_SCVA_MEL_TVA_TIMING_ONLY)
    result.qndScvaShape = tables.qndScva.tva->shape.data();
#endif
  }
#endif
  return result;
"""
        assert text.count(anchor) == 1, "SCVA melodic TVA return anchor drift"
        text = text.replace(anchor, candidate)

    level_marker = "QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY"
    if level_marker not in text:
        anchor = "#endif\n  return result;\n"
        levels = """#endif
#if defined(QND_ENABLE_SCVA_MEL_TVA_CANDIDATE) || \\
    defined(QND_ENABLE_SCVA_MEL_TVA_LEVELS_ONLY)
  const auto nativeLevels = qnd::scvaMelodicTvaLevelCandidate(
      tables.qndScva, raw, static_cast<int>(midiNote), levelByte,
      static_cast<int>(binding.zoneLevel),
      static_cast<int>(partial.sccoreToneLevel));
  if (nativeLevels.valid)
    result.stageLevels = nativeLevels.stageGains;
#endif
  return result;
"""
        assert text.count(anchor) == 1, "SCVA melodic TVA level-target anchor drift"
        text = text.replace(anchor, levels)

    release_marker = "QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY"
    if release_marker not in text:
        anchor = "  return result;\n"
        release_scale = """#if defined(QND_ENABLE_SCVA_MEL_TVA_RELEASE_SCALE_ONLY)
  result.qndScvaReleaseScaleOnly = true;
#endif
  return result;
"""
        begin = text.index("Sc88DryTvaParameters sccoreReferenceTvaParameters(")
        end = text.index("\n}", begin) + 2
        function = text[begin:end]
        position = function.rfind(anchor)
        assert position >= 0 and function[position + len(anchor):].strip() == "}", "SCVA melodic TVA release-scale anchor drift"
        function = function[:position] + release_scale + function[position + len(anchor):]
        text = text[:begin] + function + text[end:]
    # Validate and prepare the generated source before writing it, so anchor
    # drift cannot leave a partially applied TVA candidate.
    path.write_text(text, encoding="utf-8")
