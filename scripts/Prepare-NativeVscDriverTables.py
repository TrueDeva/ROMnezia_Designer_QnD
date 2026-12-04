"""Use immutable voice tables owned by the prepared VSC bank."""

TABLE_FILES = {
    "vsc32_native_lookup_tables.inc",
    "vsc32_native_tva_tables.inc",
    "vsc32_native_lfo_tables.inc",
    "vsc32_native_lfo_period_table.inc",
    "vsc32_native_lfo_phase_table.inc",
    "vsc32_native_lfo_pitch_table.inc",
    "vsc32_native_tvf_base_tables.inc",
}

# Normalize only these exact initializer bodies in the owner-data source set.
# The complete resulting source is covered by the variant's tree pin.
def strip_inline_payload(relative, data):
    filename = relative.rsplit("/", 1)[-1]
    if filename == "vsc32_realtime.cpp":
        names = ("kNativeVoiceReserve", "kNativeDescendingParts", "kNativeGsToneDenials")
    elif filename == "vsc32_effects.cpp":
        names = ("kReverbMacroRecords",)
    else:
        return data
    text = data.decode("utf-8")
    for name in names:
        anchor = f" {name}{{"
        if text.count(anchor) != 1:
            raise ValueError(f"Expected one native table initializer for {name}")
        start = text.index(anchor) + len(anchor)
        end = text.index(";", start)
        text = text[:start] + "}" + text[end:]
    return text.encode("utf-8")


def waveset_header(text, replace):
    text = replace(text, '#include "qnd_vsc32_native/adel/rack_profile.h"',
                   '#include "qnd_vsc32_native/adel/rack_profile.h"\n'
                   '#include "qnd_vsc32_native/adel/backends/vsc32_driver_voice_tables.h"\n'
                   '#include "qnd_vsc32_native/adel/backends/vsc32_driver_system_tables.h"\n\n#include <memory>')
    return replace(text, "  Vsc32DefinitionTopology topology;",
                   "  Vsc32DefinitionTopology topology;\n"
                   "  std::shared_ptr<const Vsc32DriverVoiceTables> driverVoiceTables;\n"
                   "  std::shared_ptr<const Vsc32DriverSystemTables> driverSystemTables;")


def backend(text, replace, require_owner):
    text = replace(text, "    std::vector<Vsc32PreparedBank> banks;\n    banks.reserve",
                   "    const auto voiceTables = driverData\n"
                   "        ? std::make_shared<const Vsc32DriverVoiceTables>(readVsc32MappedVoiceTables(*driverData))\n"
                   "        : nullptr;\n"
                   "    const auto systemTables = driverData\n"
                   "        ? std::make_shared<const Vsc32DriverSystemTables>(readVsc32MappedSystemTables(*driverData))\n"
                   "        : nullptr;\n"
                   "    std::vector<Vsc32PreparedBank> banks;\n    banks.reserve")
    text = replace(text, "      if (driverData) prepareOwnerDriverTables(*bank, *driverData, preparationOptions_);",
                   "      if (driverData) prepareOwnerDriverTables(*bank, *driverData, preparationOptions_);\n"
                   "      bank->driverVoiceTables = voiceTables;\n"
                   "      bank->driverSystemTables = systemTables;")
    if require_owner:
        text = replace(text, "    for (const auto& bank : vsc32->banks()) {",
                       "    for (const auto& bank : vsc32->banks()) {\n"
                       "      if (!bank.driverVoiceTables)\n"
                       '        return {nullptr, "Virtual Bank requires verified owner driver voice tables. Run Setup again."};\n'
                       "      if (!bank.driverSystemTables)\n"
                       '        return {nullptr, "Virtual Bank requires verified owner driver system tables. Run Setup again."};')
    return text


def voice_header(text, replace):
    params = (
        "    std::uint8_t selector, std::uint8_t keySelector",
        "    std::int32_t runtimeOffset = 0",
        "    float channelBase",
        "    const Vsc32NativeTvfBaseVoiceInputs& inputs",
        "    const Vsc32NativeDrumCallbackInputs& inputs",
        "                                           float phase",
        "    float fadeStep",
    )
    for param in params:
        text = replace(text, param + ") noexcept;",
                       param + ",\n    const Vsc32DriverVoiceTables* owner = nullptr) noexcept;")
    return replace(text, "const Vsc32NativeLookupTables&\nvsc32NativeLookupTables()",
                   "Vsc32NativeLookupTables\nvsc32NativeLookupTables(const Vsc32DriverVoiceTables* owner = nullptr)")


def voice_source(text, replace):
    text = replace(text, '#include "generated/vsc32_native_lookup_tables.inc"', """#if !defined(QND_VSC_OWNER_VOICE_TABLES)
#include "generated/vsc32_native_lookup_tables.inc" """.rstrip())
    text = replace(text, '#include "generated/vsc32_native_tvf_base_tables.inc"',
                   '#include "generated/vsc32_native_tvf_base_tables.inc"\n#endif')
    # Keep the independently configurable gain fallback out of the guard.
    gain = '#include "generated/vsc32_native_tvf_gain_tables.inc"\n'
    if gain in text:
        text = replace(text, gain, "")
        text = replace(text, '\nnamespace qnd_vsc32_native::adel::backends {',
                       '\n' + gain + '\nnamespace qnd_vsc32_native::adel::backends {')
    text = replace(text, "namespace {\n\nfloat tenthPowerComplement", """namespace {

const Vsc32DriverVoiceTables& driverVoiceTables(const Vsc32DriverVoiceTables* owner) noexcept {
#if defined(QND_VSC_OWNER_VOICE_TABLES)
  // Playback admission requires an owner table block. Diagnostic helpers can
  // still be called with an absent block, which carries no recovered values.
  static constexpr Vsc32DriverVoiceTables fallback{};
#else
  static constexpr Vsc32DriverVoiceTables fallback{
    vsc32NativeLfoTablesDetail::period,
    vsc32NativeLfoTablesDetail::phaseDenominator,
    vsc32NativeLfoTablesDetail::pitchOffset,
    vsc32NativeLfoTablesDetail::sine,
    vsc32NativeTvaTablesDetail::tvaIndex,
    vsc32NativeTvaTablesDetail::tvaDurationCurve,
    vsc32NativeTablesDetail::tvfBase,
    vsc32NativeTablesDetail::tvfScale,
    vsc32NativeTvfBaseTablesDetail::rows,
  };
#endif
  return owner != nullptr ? *owner : fallback;
}

float tenthPowerComplement""")
    text = replace(text, """const Vsc32NativeLookupTables& vsc32NativeLookupTables() noexcept {
  static const Vsc32NativeLookupTables tables{
    vsc32NativeTablesDetail::tvfBase,
    vsc32NativeTablesDetail::tvfScale,
    vsc32NativeTablesDetail::tvaCurve,
    vsc32NativeTablesDetail::tvfModulationMap,
    5U,
    vsc32NativeTvaTablesDetail::tvaIndex,
    vsc32NativeTvaTablesDetail::tvaDurationCurve,
    vsc32NativeTvaTablesDetail::tvaAttackMap1,
    vsc32NativeTvaTablesDetail::tvaAttackMap4,
    vsc32NativeTvaTablesDetail::tvaReleaseMap1,
    vsc32NativeTvaTablesDetail::tvaReleaseMap4,""", """Vsc32NativeLookupTables vsc32NativeLookupTables(const Vsc32DriverVoiceTables* owner) noexcept {
  const auto& voice = driverVoiceTables(owner);
  return {
    voice.tvfBase,
    voice.tvfScale,
#if defined(QND_VSC_OWNER_VOICE_TABLES)
    {}, {}, 0U,
#else
    vsc32NativeTablesDetail::tvaCurve,
    vsc32NativeTablesDetail::tvfModulationMap,
    5U,
#endif
    voice.tvaIndex,
    voice.tvaDurationCurve,
#if defined(QND_VSC_OWNER_VOICE_TABLES)
    {}, {}, {}, {},
#else
    vsc32NativeTvaTablesDetail::tvaAttackMap1,
    vsc32NativeTvaTablesDetail::tvaAttackMap4,
    vsc32NativeTvaTablesDetail::tvaReleaseMap1,
    vsc32NativeTvaTablesDetail::tvaReleaseMap4,
#endif""")
    text = replace(text, "  };\n  return tables;\n}\n\nvoid Vsc32TvaStage::configure",
                   "  };\n}\n\nvoid Vsc32TvaStage::configure")
    for param in (
        "                                     const std::uint8_t keySelector",
        "    const std::int32_t runtimeOffset",
        "                           const float channelBase",
        "    const Vsc32NativeTvfBaseVoiceInputs& inputs",
        "    const Vsc32NativeDrumCallbackInputs& inputs",
        "                             const float phase",
        "                        const float fadeStep",
    ):
        text = replace(text, param + ") noexcept {",
                       param + ",\n    const Vsc32DriverVoiceTables* owner) noexcept {")
    for old, new in (
        ("vsc32NativeLfoTablesDetail::period[", "driverVoiceTables(owner).period["),
        ("vsc32NativeLfoTablesDetail::phaseDenominator[", "driverVoiceTables(owner).phaseDenominator["),
        ("vsc32NativeLfoTablesDetail::pitchOffset[", "driverVoiceTables(owner).pitchOffset["),
        ("const auto& table = vsc32NativeLfoTablesDetail::sine;", "const auto& table = driverVoiceTables(owner).sine;"),
        ("vsc32NativeTvfBaseTablesDetail::rows.size()", "driverVoiceTables(owner).tvfKeyFollow.size()"),
        ("vsc32NativeTvfBaseTablesDetail::rows[selector]", "driverVoiceTables(owner).tvfKeyFollow[selector]"),
        ("inputs.lfoPhaseState308);", "inputs.lfoPhaseState308, owner);"),
        ("inputs.pitchLfoState310);", "inputs.pitchLfoState310, owner);"),
        ("vsc32NativeLfoWaveform(waveform, state.phase);", "vsc32NativeLfoWaveform(waveform, state.phase, owner);"),
    ):
        text = replace(text, old, new)
    return text


def realtime(text, replace, reference=False):
    text = replace(text, "namespace qnd_vsc32_native::adel::backends {",
                   'namespace qnd_vsc32_native::adel::backends {\n#include "snapshot_padding.inc"')
    text = replace(text, "  blob->state = state_.snapshot();",
                   "  blob->state = state_.snapshot();\n  clearGsSnapshotPadding(blob->state);")
    text = replace(text, "  blob->controllers = controllers_;",
                   "  blob->controllers = controllers_;\n"
                   "  for (auto& controller : blob->controllers) clearControllerSnapshotPadding(controller);")
    text = replace(text, "  }\n  if (effects_ != nullptr) effects_->snapshot(blob->effects);",
                   "    clearVoiceSnapshotPadding(target);\n"
                   "  }\n  if (effects_ != nullptr) effects_->snapshot(blob->effects);")
    text = replace(text, "DAT_001A29F8, normalized", "DAT_001A2974, normalized")
    priority = "constexpr std::array<std::uint8_t, 16U> kNativeDescendingParts{"
    first = text.index(priority)
    last = text.index(";", first) + 1
    text = text[:first] + text[last:]
    if reference:
        first = text.index("// AAFE2's normal GS resolver")
        last = text.index(";", text.index("kNativeGsToneDenials{", first)) + 1
        text = text[:first] + text[last:]
    else:
        text = replace(text, "} // namespace\n\nVsc32DryEngine::Vsc32DryEngine(",
                       """} // namespace

bool vsc32GsToneDenied(const Vsc32DriverSystemTables* owner,
    const std::array<std::uint8_t, 2>& coordinate) noexcept {
  const auto& denials = owner != nullptr ? owner->gsDenials : kNativeGsToneDenials;
  return std::find(denials.begin(), denials.end(), coordinate) != denials.end();
}

Vsc32DryEngine::Vsc32DryEngine(""")
    text = replace(text, "float nativeExponent(const Vsc32PreparedBank& bank,", """const Vsc32DriverSystemTables* driverSystemTables(
    std::span<const Vsc32PreparedBank> banks) noexcept {
  return banks.empty() ? nullptr : banks.front().driverSystemTables.get();
}

const auto& nativeVoiceReserve(std::span<const Vsc32PreparedBank> banks) noexcept {
  const auto* tables = driverSystemTables(banks);
  return tables != nullptr ? tables->voiceReserve : kNativeVoiceReserve;
}

float nativeExponent(const Vsc32PreparedBank& bank,""")
    text = replace(text, "std::make_unique<Vsc32EffectRack>(sampleRate)",
                   "std::make_unique<Vsc32EffectRack>(sampleRate, driverSystemTables(banks))")
    text = replace(text, "voiceReserve_ = kNativeVoiceReserve;",
                   "voiceReserve_ = nativeVoiceReserve(banks_);", 2)
    text = replace(text, "  for (const auto part : kNativeDescendingParts)\n",
                   "  for (std::size_t physical = 16; physical-- > 0;) {\n"
                   "    const auto part = vsc32MidiPartForPhysicalPart(physical);\n", 2)
    text = replace(text, "      break;\n    }\n  if (selectedPart < 0 && occupancy[requestedPart]",
                   "      break;\n    }\n  }\n  if (selectedPart < 0 && occupancy[requestedPart]")
    text = replace(text, "        !(protectedCount != 0U && part == requestedPart && occupancy[part] == 1U))\n"
                         "      selectedPart = part;",
                   "        !(protectedCount != 0U && part == requestedPart && occupancy[part] == 1U))\n"
                   "      selectedPart = static_cast<int>(part);\n  }")
    text = replace(text, "      selectedPart = part;\n      break;",
                   "      selectedPart = static_cast<int>(part);\n      break;")
    text = replace(text, """        supported = std::find(kNativeGsToneDenials.begin(),
            kNativeGsToneDenials.end(), coordinate) == kNativeGsToneDenials.end() &&""",
                   "        supported = !vsc32GsToneDenied(bank->driverSystemTables.get(), coordinate) &&")
    voice_tables = "voice.bank->driverVoiceTables.get()"
    for old, new, count in (
        ("vsc32NativeLookupTables()", f"vsc32NativeLookupTables({voice_tables})", 6),
        ("vsc32NativeDrumCallbackLanes(inputs)", f"vsc32NativeDrumCallbackLanes(inputs, {voice_tables})", 1),
        ("                                                   64U, 0.0F);",
         "                                                   64U, 0.0F, bank->driverVoiceTables.get());", 1),
        ("tone.lfoIntervalSource, 64U);", "tone.lfoIntervalSource, 64U, bank->driverVoiceTables.get());", 1),
        ("tone.lfoFadeSource, 0x40U);", "tone.lfoFadeSource, 0x40U, bank->driverVoiceTables.get());", 1),
        ("tone.lfoPhaseSource, 0x40U, 0);", "tone.lfoPhaseSource, 0x40U, 0, bank->driverVoiceTables.get());", 1),
        ("vsc32NativeTvfBaseVoice3c(tvfBaseInputs)",
         "vsc32NativeTvfBaseVoice3c(tvfBaseInputs, bank->driverVoiceTables.get())", 1),
        ("                                                    part.toneModify[7U]);",
         f"                                                    part.toneModify[7U], {voice_tables});", 1),
        ("voice.lfoUpdateInterval, voice.lfoFadeStep);",
         f"voice.lfoUpdateInterval, voice.lfoFadeStep, {voice_tables});", 2),
    ):
        text = replace(text, old, new, count)
    return text


def effects_header(text, replace):
    text = replace(text, '#include "qnd_vsc32_native/adel/midi_state.h"',
                   '#include "qnd_vsc32_native/adel/midi_state.h"\n'
                   '#include "qnd_vsc32_native/adel/backends/vsc32_driver_system_tables.h"')
    text = replace(text, "  explicit Vsc32EffectRack(double sampleRate) noexcept;",
                   "  explicit Vsc32EffectRack(double sampleRate,\n"
                   "      const Vsc32DriverSystemTables* owner = nullptr) noexcept;")
    return replace(text, "  double sampleRate_{};", "  double sampleRate_{};\n"
                   "  const std::array<Vsc32DriverReverbRecord, 6>* reverbMacros_;")


def effects_source(text, replace):
    first = text.index("struct ReverbMacroRecord final {")
    last = text.index("constexpr std::array<ReverbMacroRecord, 6U>", first)
    text = text[:first] + text[last:]
    text = replace(text, "std::array<ReverbMacroRecord, 6U>", "std::array<Vsc32DriverReverbRecord, 6U>")
    text = replace(text, "Vsc32EffectRack::Vsc32EffectRack(const double sampleRate) noexcept\n"
                         "  : sampleRate_(sampleRate),",
                   "Vsc32EffectRack::Vsc32EffectRack(const double sampleRate,\n"
                   "    const Vsc32DriverSystemTables* owner) noexcept\n"
                   "  : sampleRate_(sampleRate),\n"
                   "    reverbMacros_(owner != nullptr ? &owner->reverb : &kReverbMacroRecords),")
    text = replace(text, "  reverbFilterC0_ = 0.25F;\n  reverbFilterC1_ = -0.40625F;",
                   "  reverbFilterC0_ = reverbMacros_->front().filterC0;\n"
                   "  reverbFilterC1_ = reverbMacros_->front().filterC1;")
    return replace(text, "kReverbMacroRecords[recordIndex]", "(*reverbMacros_)[recordIndex]", 3)


def transform(relative, text, replace, require_owner):
    filename = relative.rsplit("/", 1)[-1]
    if filename == "vsc32_waveset.h":
        return waveset_header(text, replace)
    if filename in ("vsc32_backend.cpp", "vsc32_reference_backend.cpp"):
        return backend(text, replace, require_owner)
    if filename == "vsc32_voice.h":
        return voice_header(text, replace)
    if filename == "vsc32_voice.cpp":
        return voice_source(text, replace)
    if filename in ("vsc32_realtime.cpp", "vsc32_reference_realtime.cpp"):
        return realtime(text, replace, filename == "vsc32_reference_realtime.cpp")
    if filename == "vsc32_effects.h":
        return effects_header(text, replace)
    if filename == "vsc32_effects.cpp":
        return effects_source(text, replace)
    return text
