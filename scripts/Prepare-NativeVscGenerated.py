"""Attach the generated-only sample path to the prepared Virtual Bank renderer."""

import hashlib


INCLUDE = "include/qnd_vsc32_native/adel/backends/"
PINS = {
    INCLUDE + "vsc32_backend.h": "338a34595fa7783e08d4c3860cfc82593ac94d64da08d6640f77930999562a02",
    INCLUDE + "vsc32_realtime.h": "dd57d4d3c6879fbd5bb0374111cdd12fbcde3b28cd0cc237452ebe135c000196",
    INCLUDE + "vsc32_waveset.h": "50731c21d288a45b51a2269a78e80433c5839a790cdd9f598247f258903620e4",
    "src/vsc32_backend.cpp": "e3f1e61cf59727599ff6a9711ea2daec56a4fbfeb038d11c669c5c0771d40c29",
    "src/vsc32_realtime.cpp": "cc84cc4789a3604a6aba8405a28c7093f02005edc7964feabf07f63c6450241e",
}
def digest(data):
    return hashlib.sha256(data).hexdigest()


def replace(text, old, new, count=1):
    if text.count(old) != count:
        raise ValueError(f"Expected {count} anchored occurrences of {old[:88]!r}")
    return text.replace(old, new)


def replace_last(text, old, new):
    head, found, tail = text.rpartition(old)
    if not found:
        raise ValueError(f"Missing final occurrence of {old[:88]!r}")
    return head + new + tail


def omit_shadowed_tables(relative, text):
    if relative == "src/vsc32_waveset.cpp":
        text = replace(text, '#include "generated/vsc32_native_program_map.inc"\n', "")
        return replace(text, """vsc32ProgramMap(const Vsc32Profile profile) noexcept {
  switch (profile) {
    case Vsc32Profile::sc55: return vsc32Sc55ProgramMap;
    case Vsc32Profile::sc88: return vsc32Sc88ProgramMap;
    case Vsc32Profile::sc88pro: return vsc32Sc88proProgramMap;
  }
  return {};
}""", """vsc32ProgramMap(Vsc32Profile) noexcept {
  return {};
}""")
    if relative == "src/vsc32_voice.cpp":
        text = replace(text, '#include "generated/vsc32_native_tvf_gain_tables.inc"\n', "")
        for name in ("tvfGainMap", "tvfGainModulationMap", "tvfGainCurve"):
            text = replace(text, f"vsc32NativeTvfGainTablesDetail::{name},", "{},")
    if relative == "src/vsc32_backend.cpp":
        text = replace(text, "      prepareVoiceBindings(*bank);", """      if (!bank->topology.variationTablePresent) {
        result.error = "VSC32 requires the literal program variation table";
        return result;
      }
      prepareVoiceBindings(*bank);""")
    return text


def backend_header(text):
    return replace(text, "} // namespace qnd_vsc32_native::adel::backends", """// Off-thread inspection for the bounded setup projector.
[[nodiscard]] std::span<const Vsc32PreparedBank>
preparedVsc32Banks(const PreparedModel& model) noexcept;

/** Consume a verified, generated-only Factory bank without retaining raw
 * WaveSet data. Pass the SHA-256 of the validated child ledger, which binds
 * the exact projected controls, patch map and fitted float assets. */
[[nodiscard]] PreparationResult prepareGeneratedVsc32(
    const BackendDescriptor& descriptor, std::vector<Vsc32PreparedBank> banks,
    Vsc32Profile defaultProfile, std::vector<RomFingerprint> sourcePins,
    Sha256Digest verifiedCacheIdentity);

} // namespace qnd_vsc32_native::adel::backends""")


def wave_header(text):
    text = replace(text, "#include <optional>\n", "#include <memory>\n#include <optional>\n")
    return replace(text, "  std::vector<std::int8_t> pcm;\n", """  std::vector<std::int8_t> pcm;
  // V1 owns its floats by descriptor. V2 shares each fitted waveform across
  // all aliases, while retaining independent native descriptor indices.
  std::vector<std::vector<float>> generatedPcm;
  std::vector<std::shared_ptr<const std::vector<float>>> sharedGeneratedPcm;

  [[nodiscard]] std::span<const float> generatedWave(std::size_t index) const noexcept {
    if (!sharedGeneratedPcm.empty()) {
      if (index < sharedGeneratedPcm.size() && sharedGeneratedPcm[index])
        return *sharedGeneratedPcm[index];
    } else if (index < generatedPcm.size()) {
      return generatedPcm[index];
    }
    return {};
  }
""")


def realtime_header(text):
    text = replace(text, '#include "qnd_vsc32_native/adel/render.h"',
                   '#include "qnd_vsc32_native/adel/render.h"\n#include "qnd_vsc32_native/adel/backends/vsc32_generated_tvf.h"')
    text = replace(text, "                 Vsc32Profile profile = Vsc32Profile::sc88pro) noexcept;",
                   """                 Vsc32Profile profile = Vsc32Profile::sc88pro,
                 std::optional<Sha256Digest> generatedIdentity = std::nullopt) noexcept;""")
    text = replace(text, "  static constexpr std::uint16_t kStateVersion = 0x8015U;",
                   """  static constexpr std::uint16_t kStateVersion = 0x8015U;
  static constexpr std::uint16_t kGeneratedStateVersion = 0x8016U;
  struct GeneratedStateTail {
    Sha256Digest identity{};
    std::array<double, vsc32MaximumVoices> filterHistory{};
  };""")
    text = replace_last(text, "    Vsc32NativeD4E10LaneState tvfD4E10Lane{};",
                        """    Vsc32NativeD4E10LaneState tvfD4E10Lane{};
    WideTvfState generatedTvf{};""")
    return replace(text, "  std::span<const Vsc32PreparedBank> banks_;",
                   """  std::span<const Vsc32PreparedBank> banks_;
  const std::optional<Sha256Digest> generatedIdentity_;""")


GENERATED_BACKEND = """std::span<const Vsc32PreparedBank> preparedVsc32Banks(const PreparedModel& model) noexcept {
  const auto* vsc = dynamic_cast<const Vsc32Model*>(&model);
  return vsc != nullptr ? vsc->banks() : std::span<const Vsc32PreparedBank>{};
}

PreparationResult prepareGeneratedVsc32(
    const BackendDescriptor& descriptor, std::vector<Vsc32PreparedBank> banks,
    const Vsc32Profile defaultProfile, std::vector<RomFingerprint> sourcePins,
    const Sha256Digest verifiedCacheIdentity) {
  PreparationResult result;
  constexpr auto missing = std::uint16_t{0xffff};
  constexpr std::array<std::uint16_t, 6> programs{48, 52, 45, 4, 88, 89};
  constexpr std::array<std::uint16_t, 6> tones{103, 110, 160, 13, 525, 529};
  constexpr std::array<std::size_t, 4> profileRoutes{0, 2, 3, 6};
  std::array<bool, 3> profiles{};
  if (descriptor.id != "gehenna.roland.vsc32" ||
      verifiedCacheIdentity == Sha256Digest{} || banks.size() != profiles.size() ||
      static_cast<std::size_t>(defaultProfile) >= profiles.size()) {
    result.error = "Invalid generated Virtual Bank identity.";
    return result;
  }

  const bool fullLayout = !banks.front().sharedGeneratedPcm.empty();
  for (auto& bank : banks) {
    const auto profile = static_cast<std::size_t>(bank.profile);
    const auto layoutMatches = fullLayout
        ? bank.generatedPcm.empty() && bank.sharedGeneratedPcm.size() == bank.topology.samples.size() &&
          bank.topology.drumProgramTablePresent && !bank.topology.drumKits.empty() &&
          bank.drumDefinitionsPresent && bank.drumDefinitionsOwnerDerived
        : bank.sharedGeneratedPcm.empty() && bank.generatedPcm.size() == bank.topology.samples.size() &&
          !bank.topology.drumProgramTablePresent && bank.topology.drumKits.empty() && !bank.drumDefinitionsPresent;
    if (profile >= profiles.size() || profiles[profile] || !bank.pcm.empty() ||
        !bank.definition.empty() || !layoutMatches ||
        bank.packedTvfOwnerStatesPresent || bank.privateCallbackStatesPresent ||
        !bank.topology.variationTablePresent ||
        !bank.portamentoDurationTablePresent || !bank.pitchDurationMapsPresent ||
        !bank.pitchEnvelopeScaleTablePresent || !bank.tvfDurationMapsPresent ||
        !bank.tvfCutoffFactorsPresent || !bank.gainTablesPresent ||
        !bank.tvaDurationMapsPresent || !bank.panTablePresent ||
        bank.pitchDurationMapA.size() != 2048 || bank.pitchDurationMapB.size() != 2048 ||
        bank.tvfDurationMapA.size() != 2048 || bank.tvfDurationMapB.size() != 2048 ||
        bank.topology.samples.size() >= missing ||
        !std::ranges::all_of(bank.panTable, [](float value) {
          return std::isfinite(value) && value >= 0.0f && value <= 1.0f;
        })) {
      result.error = "Generated Virtual Bank has an invalid control or sample layout.";
      return result;
    }
    profiles[profile] = true;

    if (fullLayout) {
      bool playable = false;
      for (std::size_t index = 0; index < bank.topology.samples.size(); ++index) {
        const auto pcm = bank.generatedWave(index);
        if (pcm.empty()) continue;
        const auto& wave = bank.topology.samples[index];
        if ((wave.loopMode != 0 && (wave.loopMode != 2 || wave.loopLength != 17)) ||
            !vsc32NativePhaseGeometry(wave.sampleLength, wave.loopLength).has_value() ||
            pcm.size() != wave.sampleLength ||
            !std::ranges::all_of(pcm, [](float sample) { return std::isfinite(sample); })) {
          result.error = "Full Virtual Bank waveform is invalid.";
          return result;
        }
        playable = true;
      }
      if (!playable) {
        result.error = "Full Virtual Bank profile has no waveforms.";
        return result;
      }
      prepareVoiceBindings(bank);
      continue;
    }

    std::array<std::uint16_t, Vsc32DefinitionTopology::variationEntryCount> expected;
    expected.fill(missing);
    std::vector<bool> referenced(bank.generatedPcm.size());
    for (auto route = profileRoutes[profile]; route < profileRoutes[profile + 1]; ++route) {
      const auto toneIndex = tones[route];
      expected[programs[route]] = toneIndex;  // Literal MSB 0 route.
      if (toneIndex >= bank.topology.tones.size()) {
        result.error = "Generated Virtual Bank tone is missing.";
        return result;
      }
      const auto& tone = bank.topology.tones[toneIndex];
      if (tone.partialMask != 1 || tone.record.size() <= 0x0d ||
          tone.pitchCurveSelector >= bank.pitchCurveRowPresent.size() ||
          !bank.pitchCurveRowPresent[tone.pitchCurveSelector] ||
          tone.partials[0].lower > 1 || tone.partials[0].upper < 127) {
        result.error = "Generated Virtual Bank tone differs from the Factory route.";
        return result;
      }
      for (unsigned key = 0; key < 128; ++key) {
        const auto wave = vsc32SelectZoneSample(bank.topology, tone.partials[0], static_cast<std::uint8_t>(key));
        if (wave == missing || wave >= referenced.size()) {
          result.error = "Generated Virtual Bank has an unresolved Factory sample.";
          return result;
        }
        referenced[wave] = true;
      }
    }
    if (bank.topology.variationToneIndices != expected) {
      result.error = "Generated Virtual Bank contains a missing or extra Factory route.";
      return result;
    }
    for (std::size_t index = 0; index < referenced.size(); ++index) {
      const auto& pcm = bank.generatedPcm[index];
      if (!referenced[index]) {
        if (!pcm.empty()) {
          result.error = "Generated Virtual Bank has an unreferenced waveform.";
          return result;
        }
        continue;
      }
      const auto& wave = bank.topology.samples[index];
      if (wave.loopMode != 0 || wave.loopLength < 2 || wave.loopLength >= wave.sampleLength ||
          pcm.size() != wave.sampleLength ||
          !std::ranges::all_of(pcm, [](float sample) { return std::isfinite(sample); })) {
        result.error = "Generated Virtual Bank waveform is invalid.";
        return result;
      }
    }
    prepareVoiceBindings(bank);
  }

  result.model = std::make_unique<Vsc32Model>(
      descriptor, std::move(sourcePins), std::move(banks), defaultProfile, verifiedCacheIdentity);
  return result;
}

"""


def backend_source(text):
    text = replace(text, "             std::vector<Vsc32PreparedBank> banks, const Vsc32Profile defaultProfile)\n    : descriptor_",
                   """             std::vector<Vsc32PreparedBank> banks, const Vsc32Profile defaultProfile,
             std::optional<Sha256Digest> generatedIdentity = std::nullopt)
    : descriptor_""")
    text = replace(text, "      banks_(std::move(banks)), defaultProfile_(defaultProfile) {}",
                   "      banks_(std::move(banks)), defaultProfile_(defaultProfile), generatedIdentity_(generatedIdentity) {}")
    text = replace(text, "  [[nodiscard]] Vsc32Profile defaultProfile() const noexcept { return defaultProfile_; }",
                   """  [[nodiscard]] Vsc32Profile defaultProfile() const noexcept { return defaultProfile_; }
  [[nodiscard]] std::optional<Sha256Digest> generatedIdentity() const noexcept { return generatedIdentity_; }""")
    text = replace(text, "  Vsc32Profile defaultProfile_;\n", "  Vsc32Profile defaultProfile_;\n  std::optional<Sha256Digest> generatedIdentity_;\n")
    text = replace(text, "                                           vsc32->defaultProfile()), {}};",
                   "                                           vsc32->defaultProfile(), vsc32->generatedIdentity()), {}};")
    return replace_last(text, "} // namespace qnd_vsc32_native::adel::backends",
                        GENERATED_BACKEND + "} // namespace qnd_vsc32_native::adel::backends")


GENERATED_RENDER = """    if (generatedIdentity_.has_value()) {
      const auto& descriptor = voice.bank->topology.samples[voice.sampleIndex];
      const auto sample = sampleAtFloat(voice.bank->generatedWave(voice.sampleIndex),
          descriptor.sampleLength, descriptor.loopLength, descriptor.loopMode, voice.nativePhaseQ15);
      const double routedSample = stepWideTvf(
          voice.generatedTvf, sample, voice.tvfCoefficient.currentFixed,
          voice.tvfCoefficient.outputSelector, 32767, voice.tvfFilterEnabled) * voice.envelopeLevel;
      const auto& part = state_.part(0U, voice.channel);
      const auto& global = state_.global(0U);
      const auto partialPan = voice.bank->topology.tones[voice.toneIndex]
                                  .partials[voice.partialIndex].panSource9;
      const int keyPan = voice.drumVoice ? voice.drumPan : 64;
      const auto index = static_cast<std::size_t>(std::clamp(
          int(partialPan) + keyPan + 64 + int(global.masterPan) + int(part.pan) - 256, 1, 127));
      wideLeft += routedSample * voice.bank->panTable[128U - index];
      wideRight += routedSample * voice.bank->panTable[index];
      wideReverb += routedSample * (voice.drumVoice ? voice.drumReverbSend : part.reverbSend) / 127.0;
      wideChorus += routedSample * (voice.drumVoice ? voice.drumChorusSend : part.chorusSend) / 127.0;
      wideDelay += routedSample * (voice.drumVoice ? voice.drumDelaySend : part.delaySend) / 127.0;
    } else {
"""


def realtime_source(text):
    text = replace(text, '#include "qnd_vsc32_native/adel/backends/vsc32_realtime.h"',
                   '#include "qnd_vsc32_native/adel/backends/vsc32_realtime.h"\n#include "qnd_vsc32_native/adel/backends/vsc32_generated_pcm.h"')
    text = replace(text, "    const Vsc32Profile profile) noexcept\n  : banks_(banks), sampleRate_(sampleRate), profile_(profile),",
                   """    const Vsc32Profile profile,
    const std::optional<Sha256Digest> generatedIdentity) noexcept
  : banks_(banks), generatedIdentity_(generatedIdentity), sampleRate_(sampleRate), profile_(profile),""")
    text = replace(text, "  return sizeof(StateBlob);",
                   "  return sizeof(StateBlob) + (generatedIdentity_ ? sizeof(GeneratedStateTail) : 0);")
    text = replace(text, "  if (output.size() < sizeof(StateBlob)) return StateStatus::invalidBuffer;",
                   "  if (output.size() < stateSize()) return StateStatus::invalidBuffer;")
    text = replace(text, "  blob->version = kStateVersion;\n  blob->bytes = static_cast<std::uint32_t>(sizeof(StateBlob));",
                   """  blob->version = generatedIdentity_ ? kGeneratedStateVersion : kStateVersion;
  blob->bytes = static_cast<std::uint32_t>(stateSize());""")
    text = replace(text, "  std::memcpy(output.data(), blob.get(), sizeof(*blob));\n",
                   """  std::memcpy(output.data(), blob.get(), sizeof(*blob));
  if (generatedIdentity_) {
    GeneratedStateTail tail{};
    tail.identity = *generatedIdentity_;
    for (std::size_t i = 0; i < voices_.size(); ++i)
      tail.filterHistory[i] = voices_[i].generatedTvf.history;
    std::memcpy(output.data() + sizeof(*blob), &tail, sizeof(tail));
  }
""")
    text = replace(text, "  if (input.size() != sizeof(StateBlob)) return StateStatus::invalidBuffer;",
                   """  if (input.size() != stateSize()) return StateStatus::invalidBuffer;
  GeneratedStateTail generatedTail{};
  if (generatedIdentity_) {
    std::memcpy(&generatedTail, input.data() + sizeof(StateBlob), sizeof(generatedTail));
    if (generatedTail.identity != *generatedIdentity_ ||
        !std::ranges::all_of(generatedTail.filterHistory, [](double history) {
          return std::isfinite(history) && std::abs(history) <= std::numeric_limits<float>::max();
        }))
      return StateStatus::incompatibleState;
  }""")
    text = replace(text, """  if (blob->magic != kStateMagic || blob->version != kStateVersion ||
      blob->bytes != sizeof(StateBlob) ||""", """  if (blob->magic != kStateMagic ||
      blob->version != (generatedIdentity_ ? kGeneratedStateVersion : kStateVersion) ||
      blob->bytes != stateSize() ||""")
    text = replace(text, "        source.sampleIndex >= resolvedBanks[index]->topology.samples.size() ||",
                   """        source.sampleIndex >= resolvedBanks[index]->topology.samples.size() ||
        (generatedIdentity_ && (source.tvfD4E10OwnerEnabled ||
          resolvedBanks[index]->generatedWave(source.sampleIndex).empty() ||
          (resolvedBanks[index]->sharedGeneratedPcm.empty() && (source.drumVoice || source.partialIndex != 0)))) ||""")
    text = replace(text, "  voices_ = *restored;\n", """  voices_ = *restored;
  if (generatedIdentity_)
    for (std::size_t i = 0; i < voices_.size(); ++i)
      voices_[i].generatedTvf.history = generatedTail.filterHistory[i];
""")
    text = replace(text, "    if (descriptor.sampleLength == 0U) return;\n",
                   """    if (descriptor.sampleLength == 0U ||
        (generatedIdentity_ && bank->generatedWave(selectedSample).empty())) return;
""")
    text = replace(text, "  float delayInput = 0.0F;\n  for (auto& voice : voices_) {",
                   """  float delayInput = 0.0F;
  double wideLeft = 0.0, wideRight = 0.0;
  double wideReverb = 0.0, wideChorus = 0.0, wideDelay = 0.0;
  for (auto& voice : voices_) {""")
    text = replace(text, "    auto sample = sampleAt(voice);",
                   GENERATED_RENDER + "    auto sample = sampleAt(voice);")
    text = replace(text, "    // The packed renderer multiplies by the old output coefficient, then",
                   "    }\n    // The packed renderer multiplies by the old output coefficient, then")
    text = replace(text, "  if (effects_ != nullptr)\n    effects_->process(reverbInput, chorusInput, delayInput, global, left, right);\n",
                   """  if (generatedIdentity_) {
    // The next QnD stage owns signal limiting. This bound is only the
    // representable range of the float output interface, not a unity clamp.
    const auto finiteFloat = [](double value) noexcept {
      constexpr double limit = std::numeric_limits<float>::max();
      return std::isnan(value) ? 0.0f : static_cast<float>(std::clamp(value, -limit, limit));
    };
    left = finiteFloat(wideLeft);
    right = finiteFloat(wideRight);
    if (effects_ != nullptr) {
      effects_->process(finiteFloat(wideReverb), finiteFloat(wideChorus),
                       finiteFloat(wideDelay), global, left, right);
      left = finiteFloat(left);
      right = finiteFloat(right);
    }
    return;
  }
  if (effects_ != nullptr)
    effects_->process(reverbInput, chorusInput, delayInput, global, left, right);
""")
    return replace(text, "RenderStatus Vsc32DryEngine::renderPcm16(const Pcm16RenderBlock block) noexcept {\n",
                   """RenderStatus Vsc32DryEngine::renderPcm16(const Pcm16RenderBlock block) noexcept {
  if (generatedIdentity_) return RenderStatus::backendFailure;
""")


TRANSFORMS = {
    INCLUDE + "vsc32_backend.h": backend_header,
    INCLUDE + "vsc32_realtime.h": realtime_header,
    INCLUDE + "vsc32_waveset.h": wave_header,
    "src/vsc32_backend.cpp": backend_source,
    "src/vsc32_realtime.cpp": realtime_source,
}


def transform(relative, text, *, owner_voice_tables=False):
    """Extend already-transformed native core text just before emission."""
    handler = TRANSFORMS.get(relative)
    if handler is None:
        return text
    pin = PINS[relative]
    if owner_voice_tables and relative == "src/vsc32_realtime.cpp":
        pin = "75cfb40df4635b9338e8da1828dc58c46354b2983cb449d92a0a1c2ef521b04e"
    actual = digest(text.encode("utf-8"))
    if actual != pin:
        raise ValueError(f"Native Virtual Bank generated path requires reviewed source: {relative}, found {actual}")
    return handler(text)
