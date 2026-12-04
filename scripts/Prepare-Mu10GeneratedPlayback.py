"""Adapt the pinned v6 Oboe renderer in a private build directory."""

import argparse
import hashlib
from pathlib import Path


BACKEND = Path("src/mu10_experimental_backend.cpp")
BACKEND_SHA256 = "3c15772889457c46cf4dcb6287d481ba276b1394745bbb96321561b44f3f6164"

HEADER = """// QnD adapter for the locked MU-10 software-reference renderer.
#pragma once

#include "gehenna/adel/backend.h"

#include <cstddef>
#include <iosfwd>
#include <memory>
#include <span>

namespace romnezia::mu10::experimental {

// Float WAV samples in full-scale units. Carried PCM is present only for
// DPCM zones with a distinct steady traversal.
struct GeneratedOboeWave {
  std::span<const float> first;
  std::span<const float> carried;
};

void writeGeneratedOboeProjection(std::ostream&, const gehenna::adel::PreparedModel&);

[[nodiscard]] std::unique_ptr<gehenna::adel::PreparedModel> prepareGeneratedOboe(
    std::span<const std::byte> controls, std::span<const GeneratedOboeWave> waves);

} // namespace romnezia::mu10::experimental
"""

ADAPTER = r"""namespace {

struct OboeZoneGeometry {
  std::uint8_t firstKey;
  std::uint8_t lastKey;
  std::uint32_t loopStart;
  std::uint32_t loopLength;
  std::uint16_t adjustmentQ15;
  bool hasCarriedLoop;

  constexpr std::uint32_t firstFrames() const noexcept { return loopStart + loopLength + 1U; }
  constexpr std::uint32_t carriedFrames() const noexcept { return hasCarriedLoop ? loopLength : 0U; }
};

// Native decoder coordinates in first-key order. The v6 model appends its
// key-62 zone before key 12. Use stable order for the on-disk format.
constexpr std::array<OboeZoneGeometry, 6> kOboeGeneratedGeometry{{
    {12, 61, 0x03bd, 0x50, 0, true},
    {62, 69, 0x01c0, 0x38, 0, false},
    {70, 75, 0x0196, 0x28, 0, true},
    {76, 86, 0x0132, 0x1c, 0, false},
    {87, 97, 0x0c0a, 0x50, 0, false},
    {98, 107, 0x09e8, 0x40, 0x0600, false},
}};

constexpr auto kOboeFullGeometry = [] {
  std::array<OboeZoneGeometry, 7> result{};
  std::ranges::copy(kOboeGeneratedGeometry, result.begin());
  result.front().firstKey = 0;
  result[5].lastKey = 111;
  result.back() = {112, 127, 0, 0x01b9, 0, false};
  return result;
}();

void appendOboeWord(std::vector<std::byte>& out, std::uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8)
    out.push_back(static_cast<std::byte>((value >> shift) & 0xffU));
}

void writeOboeWord(std::ostream& out, std::uint32_t value) {
  const std::array<unsigned char, 4> bytes{
      static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8U),
      static_cast<unsigned char>(value >> 16U), static_cast<unsigned char>(value >> 24U)};
  out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
}

PianoPcmZone generatedZoneControls(const OboeZoneGeometry& geometry) {
  PianoPcmZone zone;
  zone.program = 68U;
  zone.firstKey = geometry.firstKey;
  zone.lastKey = geometry.lastKey;
  zone.loopStart = geometry.loopStart;
  zone.loopEnd = geometry.loopStart + geometry.loopLength;
  zone.softwareReferenceLoopAdjustmentQ15 = geometry.adjustmentQ15;
  zone.applySoftwareReferenceFilter = true;
  zone.applySoftwareReferenceOboeEnvelope = true;
  zone.softwareReferenceOboeAttackSpeedByte = geometry.firstKey >= 87U ? 0xe0U : 0x7fU;
  zone.softwareReferenceOboeAttackLevelByte = geometry.firstKey >= 87U ? 0xffU : 0U;
  zone.softwareReferenceOboeNoteOffDecaySpeedByte = geometry.firstKey >= 87U ? 0xd0U : 0xccU;
  for (std::size_t key = geometry.firstKey; key <= geometry.lastKey; ++key) {
    const bool bounded = key >= 12U && key <= 107U;
    zone.pitchStepsQ15.push_back(bounded ? kOboeMameStepsQ15[key - 12U]
        : mu10_mame_swp00_pitch_step_q15(qnd::mu10::oboeEdgePitchWord(unsigned(key))));
    zone.softwareReferenceOboeQkOffsetsByKey.push_back(bounded ? kOboeQkOffsets[key - 12U]
        : qnd::mu10::oboeEdgeQkOffset(unsigned(key)));
    zone.softwareReferenceOboeGloOffsetsByKey.push_back(qnd::mu10::oboeGloOffset(unsigned(key)));
  }
  return zone;
}

std::vector<std::byte> oboeControlsHeader(bool fullRange) {
  std::vector<std::byte> controls;
  for (const auto byte : std::string_view(fullRange ? "QNMU10C2" : "QNMU10C1"))
    controls.push_back(static_cast<std::byte>(byte));
  appendOboeWord(controls, std::uint32_t(fullRange ? kOboeFullGeometry.size() : kOboeGeneratedGeometry.size()));
  return controls;
}

void appendOboeControls(std::vector<std::byte>& out, const PianoPcmZone& zone,
                        std::uint32_t firstFrames, std::uint32_t carriedFrames) {
  const auto keys = std::size_t(zone.lastKey - zone.firstKey) + 1U;
  if (zone.pitchStepsQ15.size() != keys || zone.softwareReferenceOboeQkOffsetsByKey.size() != keys ||
      zone.softwareReferenceOboeGloOffsetsByKey.size() != keys)
    throw std::runtime_error("Invalid software-reference Oboe key table geometry");
  for (const auto value : std::array<std::uint32_t, 17>{
           zone.firstKey, zone.lastKey, firstFrames, carriedFrames,
           zone.loopStart, zone.loopEnd, zone.softwareReferenceLoopAdjustmentQ15,
           zone.applySoftwareReferenceFilter, zone.applySoftwareReferenceOboeEnvelope,
           zone.softwareReferenceOboeAttackSpeedByte, zone.softwareReferenceOboeAttackLevelByte,
           zone.softwareReferenceOboeDecaySpeedByte, zone.softwareReferenceOboeDecayLevelByte,
           zone.softwareReferenceOboeDrySendByte, zone.softwareReferenceOboeNoteOffDecaySpeedByte,
           zone.softwareReferenceOboeNoteOffDecayLevelByte, zone.softwareReferenceDecaySpeedByte})
    appendOboeWord(out, value);
  for (const auto value : zone.pitchStepsQ15) appendOboeWord(out, value);
  for (const auto value : zone.softwareReferenceOboeQkOffsetsByKey)
    appendOboeWord(out, static_cast<std::uint32_t>(value));
  for (const auto value : zone.softwareReferenceOboeGloOffsetsByKey)
    appendOboeWord(out, static_cast<std::uint32_t>(value));
}

} // namespace

void writeGeneratedOboeProjection(std::ostream& out,
                                  const gehenna::adel::PreparedModel& model) {
  const auto* experimental = dynamic_cast<const ExperimentalPreparedModel*>(&model);
  if (experimental == nullptr)
    throw std::runtime_error("Projection requires the pinned software-reference Oboe model");
  const auto& asset = *experimental->piano();
  auto controls = oboeControlsHeader(true);
  std::array<const PianoPcmZone*, kOboeFullGeometry.size()> zones{};
  for (std::size_t index = 0; index < zones.size(); ++index) {
    const auto& geometry = kOboeFullGeometry[index];
    const auto found = std::ranges::find_if(asset.zones, [&](const auto& zone) {
      return zone.program == 68U && zone.firstKey == geometry.firstKey;
    });
    if (found == asset.zones.end() || found->samples.size() != geometry.firstFrames() ||
        found->steadyLoopSamples.size() != geometry.carriedFrames())
      throw std::runtime_error("The decoded Oboe geometry differs from the pinned renderer");
    zones[index] = &*found;
    auto known = std::vector<std::byte>{};
    auto projected = std::vector<std::byte>{};
    appendOboeControls(known, generatedZoneControls(geometry),
                       geometry.firstFrames(), geometry.carriedFrames());
    appendOboeControls(projected, *found, geometry.firstFrames(), geometry.carriedFrames());
    if (known != projected)
      throw std::runtime_error("The decoded Oboe controls differ from the pinned renderer");
    controls.insert(controls.end(), projected.begin(), projected.end());
  }

  out.write("QNMU1002", 8);
  writeOboeWord(out, std::uint32_t(controls.size()));
  out.write(reinterpret_cast<const char*>(controls.data()), std::streamsize(controls.size()));
  const auto writePlane = [&](const std::vector<std::int16_t>& plane) {
    for (const auto sample : plane)
      writeOboeWord(out, std::bit_cast<std::uint32_t>(float(sample) / 32768.0F));
  };
  for (auto* zone : zones) {
    writePlane(zone->samples);
    writePlane(zone->steadyLoopSamples);
  }
  if (!out) throw std::runtime_error("Could not complete the Oboe projection stream");
}

std::unique_ptr<gehenna::adel::PreparedModel> prepareGeneratedOboe(
    std::span<const std::byte> controls, std::span<const GeneratedOboeWave> waves) {
  const bool fullRange = waves.size() == kOboeFullGeometry.size();
  const std::span<const OboeZoneGeometry> geometryByZone = fullRange
      ? std::span<const OboeZoneGeometry>(kOboeFullGeometry)
      : std::span<const OboeZoneGeometry>(kOboeGeneratedGeometry);
  if (waves.size() != geometryByZone.size())
    throw std::runtime_error("Generated Oboe wave count differs from the pinned renderer");
  auto asset = std::make_shared<PianoPcmAsset>();
  auto planes = std::make_shared<GeneratedOboePlanes>();
  asset->zones.reserve(waves.size());
  planes->reserve(waves.size());
  auto known = oboeControlsHeader(fullRange);
  for (std::size_t index = 0; index < waves.size(); ++index) {
    const auto& geometry = geometryByZone[index];
    auto zone = generatedZoneControls(geometry);
    appendOboeControls(known, zone, geometry.firstFrames(), geometry.carriedFrames());
    const auto& wave = waves[index];
    const auto finite = [](float sample) { return std::isfinite(sample); };
    if (wave.first.size() != geometry.firstFrames() ||
        wave.carried.size() != geometry.carriedFrames() ||
        !std::ranges::all_of(wave.first, finite) || !std::ranges::all_of(wave.carried, finite))
      throw std::runtime_error("Incompatible generated Oboe wave geometry or sample");
    asset->zones.push_back(std::move(zone));
    auto& plane = planes->emplace_back();
    plane.first.assign(wave.first.begin(), wave.first.end());
    plane.carried.assign(wave.carried.begin(), wave.carried.end());
  }
  if (!std::ranges::equal(controls, known))
    throw std::runtime_error("Generated Oboe controls differ from the pinned renderer");
  return std::make_unique<ExperimentalPreparedModel>(
      ExperimentalMu10Backend{}.descriptor(), nullptr, std::move(asset), std::move(planes));
}

"""

NATIVE_FILTER_INPUT = """        const auto sampleAt = [&](const std::uint64_t index) {
          if (voice.looped && hasSteadyLoop && index >= loopStart &&
              index < loopEnd)
            return static_cast<float>(
                zone.steadyLoopSamples[static_cast<std::size_t>(index - loopStart)]);
          return static_cast<float>(zone.samples[index]);
        };
        const float first = sampleAt(wrappedIndex);
        const float second = sampleAt(nextIndex);
        const float interpolated = first + (second - first) * blend;
        const auto filterInput = static_cast<std::int16_t>(std::clamp(
            std::lround(interpolated), -32768L, 32767L));
"""

GENERATED_FILTER_INPUT = """        std::int16_t filterInput;
        if (generatedWave != nullptr) {
          const auto sampleAt = [&](const std::uint64_t index) -> double {
            if (voice.looped && hasSteadyLoop && index >= loopStart && index < loopEnd)
              return generatedWave->carried[static_cast<std::size_t>(index - loopStart)];
            return generatedWave->first[static_cast<std::size_t>(index)];
          };
          const auto first = sampleAt(wrappedIndex);
          const auto second = sampleAt(nextIndex);
          // Keep the original filter's signed Q15 input. Widen the difference
          // and saturate before rounding, even with user-replaced float WAVs.
          const auto interpolated = (first + (second - first) * blend) * 32768.0;
          filterInput = static_cast<std::int16_t>(
              std::lround(std::clamp(interpolated, -32768.0, 32767.0)));
        } else {
""" + "\n".join(
    "  " + line.replace("const auto filterInput =", "filterInput =")
    for line in NATIVE_FILTER_INPUT.splitlines()
) + "\n        }\n"


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError("Pinned MU-10 source no longer has a unique anchor: " + old[:90])
    return text.replace(old, new, 1)


def adapt_oboe_range(change):
    # Keep the frozen 96-key capsule intact. Apply the separately captured
    # edge controls and seventh row only in the build-local adapter.
    change("""      if (key < 12U || key > 107U) {
        result.error = "An Oboe pitch lookup requested a key outside the captured matrix";
        return std::uint32_t{0U};
      }""", """      if (key < 12U || key > 107U)
        return mu10_mame_swp00_pitch_step_q15(qnd::mu10::oboeEdgePitchWord(key));""")
    change("""      if (zone.firstKey < 12U || zone.lastKey > 107U ||
          zone.firstKey > zone.lastKey) {""",
           """      if (zone.lastKey > 127U || zone.firstKey > zone.lastKey) {""")
    change("""        zone.softwareReferenceOboeQkOffsetsByKey.push_back(
            kOboeQkOffsets[static_cast<std::size_t>(key - 12U)]);
        zone.softwareReferenceOboeGloOffsetsByKey.push_back(
            key >= 87U && key <= 97U ? 4 : 0);""",
           """        zone.softwareReferenceOboeQkOffsetsByKey.push_back(key >= 12U && key <= 107U
            ? kOboeQkOffsets[static_cast<std::size_t>(key - 12U)] : qnd::mu10::oboeEdgeQkOffset(key));
        zone.softwareReferenceOboeGloOffsetsByKey.push_back(qnd::mu10::oboeGloOffset(key));""")
    change("    oboeLow.firstKey = 12U;", "    oboeLow.firstKey = 0U;")
    change("    oboeLow.pitchStepsQ15.reserve(50U);", "    oboeLow.pitchStepsQ15.reserve(62U);")
    change("    const auto appendOboeRow = ", """    constexpr std::array<std::uint8_t, 16> oboeTopRow3{
        0x07U, 0x53U, 0xebU, 0x00U, 0x00U, 0x00U, 0x00U, 0x01U,
        0xb9U, 0x07U, 0xedU, 0x0aU, 0x40U, 0x00U, 0x70U, 0xffU};
    const auto appendOboeRow = """)
    change("""          kOboePitchWords[static_cast<std::size_t>(pitchAnchorKey - 12U)] !=
              pitchAnchorWord || oboePitchStepForKey(pitchAnchorKey) == 0U) {""",
           """          (pitchAnchorKey >= 12U && pitchAnchorKey <= 107U
               ? kOboePitchWords[static_cast<std::size_t>(pitchAnchorKey - 12U)]
               : qnd::mu10::oboeEdgePitchWord(pitchAnchorKey)) != pitchAnchorWord ||
          oboePitchStepForKey(pitchAnchorKey) == 0U) {""")
    change("        !appendOboeRow(0x491d0U, oboeTopRow2, 98U, 107U, 98U, 0x26cfU))",
           """        !appendOboeRow(0x491d0U, oboeTopRow2, 98U, 111U, 98U, 0x26cfU) ||
        !appendOboeRow(0x491e0U, oboeTopRow3, 112U, 127U, 112U, 0x3546U))""")


def adapt_oboe_controllers(change):
    # See the MU-10 Oboe re-pedal, live bend range, bend range at Note On and
    # CC121 traces. These changes apply equally to prepared and decoded PCM.
    change("  std::uint16_t bend{8192U};\n", """  std::uint16_t bend{8192U};
  std::uint8_t bendRange{2U};
  std::uint8_t rpnMsb{127U};
  std::uint8_t rpnLsb{127U};
  bool rpnSelected{};
  double oboeBendRatio{1.0};
""")
    change("  bool sustain{};\n", "  bool sustain{};\n  bool sostenuto{};\n")
    change("  bool heldBySustain{};\n", "  bool heldBySustain{};\n  bool capturedBySostenuto{};\n")
    change("""    if (!voice.keyDown && !voice.heldBySustain) return;
    if (channels_[voice.channel].sustain) {
      voice.keyDown = false;
      voice.heldBySustain = true;
    } else {
      beginRelease(voice);
    }""", """    if (!voice.keyDown) return;
    voice.keyDown = false;
    voice.heldBySustain = channels_[voice.channel].sustain;
    if (!voice.heldBySustain && !voice.capturedBySostenuto) beginRelease(voice);""")
    change("""  void noteOff(const std::uint8_t channel, const std::uint8_t key) noexcept {
    for (auto& voice : voices_) {
      if (voice.active && voice.channel == channel && voice.key == key && voice.keyDown)
        releaseVoice(voice);
    }
  }""", """  void noteOff(const std::uint8_t channel, const std::uint8_t key) noexcept {
    Voice* oldestOboe = nullptr;
    for (auto& voice : voices_) {
      if (!voice.active || voice.channel != channel || voice.key != key || !voice.keyDown)
        continue;
      if (!voice.hasSoftwareReferenceOboeEnvelope) {
        releaseVoice(voice);
      } else if (oldestOboe == nullptr || voice.age < oldestOboe->age) {
        oldestOboe = &voice;
      }
    }
    // A Note Off consumes the oldest still-held strike of this key.
    // CC120 and CC123 follow their existing all-voice paths.
    if (oldestOboe != nullptr) releaseVoice(*oldestOboe);
  }""")
    change("""const std::uint16_t bend) const noexcept {
    const auto& zone = asset_->zones[zoneIndex];""",
           """const ChannelState& channel) const noexcept {
    const auto& zone = asset_->zones[zoneIndex];""")
    change("                            bendRatios_[bend];",
           """                            (zone.applySoftwareReferenceOboeEnvelope
                                 ? channel.oboeBendRatio : bendRatios_[channel.bend]);""")
    change("pitchStep(key, zoneIndex, channels_[channel].bend)",
           "pitchStep(key, zoneIndex, channels_[channel])")
    change("pitchStep(voice.key, voice.zoneIndex, state.bend)",
           "pitchStep(voice.key, voice.zoneIndex, state)")
    change("""      channels_[channel].bend = bend;
      for (auto& voice : voices_) {
        if (voice.active && voice.channel == channel)
          voice.stepQ32 = pitchStep(voice.key, voice.zoneIndex, bend);
      }""",
           """      auto& state = channels_[channel];
      state.bend = bend;
      // The selected range is applied only by a wheel message, even when its
      // value repeats. Retain the established QnD two-semitone pitch law.
      const auto wheelDelta = bend >= 16382U ? 8192 : std::int32_t(bend) - 8192;
      const auto pitchUnits = (wheelDelta * 800 * state.bendRange) >> 16;
      state.oboeBendRatio = state.bendRange == 2U
          ? bendRatios_[bend] : std::exp2(pitchUnits / 1200.0);
      for (auto& voice : voices_) {
        if (voice.active && voice.channel == channel)
          voice.stepQ32 = pitchStep(voice.key, voice.zoneIndex, state);
      }""")
    change("""        case 7U: state.volume = value; break;""",
           """        case 6U:
          if (state.rpnSelected && state.rpnMsb == 0U && state.rpnLsb == 0U)
            state.bendRange = std::min<std::uint8_t>(value, 24U);
          break;
        case 98U:
        case 99U: state.rpnSelected = false; break;
        case 100U: state.rpnLsb = value; state.rpnSelected = true; break;
        case 101U: state.rpnMsb = value; state.rpnSelected = true; break;
        case 7U: state.volume = value; break;""")
    change("""        case 64U: {
          const bool down = value >= 64U;
          if (state.sustain && !down) {
            for (auto& voice : voices_) {
              if (voice.active && voice.channel == channel && voice.heldBySustain) {
                beginRelease(voice);
              }
            }
          }
          state.sustain = down;
          break;
        }""",
           """        case 64U: setSustain(channel, value >= 64U); break;
        case 66U: setSostenuto(channel, value >= 64U); break;""")
    change("""          state.bend = 8192U;
          state.sustain = false;""",
           """          state.bend = 8192U;
          state.oboeBendRatio = 1.0;
          state.rpnMsb = state.rpnLsb = 127U;
          state.rpnSelected = false;
          setSustain(channel, false);""")
    change("              if (voice.heldBySustain) releaseVoice(voice);\n", "")
    change("  void applyMidi(const RenderEvent& event) noexcept {",
           """  void setSustain(const std::uint8_t channel, const bool down) noexcept {
    auto& state = channels_[channel];
    if (state.sustain == down) return;
    state.sustain = down;
    for (auto& voice : voices_) {
      if (!voice.active || voice.channel != channel || voice.keyDown) continue;
      if (voice.heldBySustain) {
        if (!down) {
          voice.heldBySustain = false;
          if (!voice.capturedBySostenuto) beginRelease(voice);
        }
        continue;
      }
      if (voice.capturedBySostenuto || !voice.hasSoftwareReferenceOboeEnvelope ||
          voice.oboeEnvelope.mode != MU10_EXPERIMENTAL_ENVELOPE_DECAY) continue;
      // A pedal re-press only retargets the running Oboe TVA. The playback
      // cursor, current attenuation, release target and filter are untouched.
      constexpr std::uint8_t sustainReleaseSpeed = 0x1aU;
      const auto releaseSpeed = voice.softwareReferenceOboeNoteOffDecaySpeedByte;
      voice.oboeEnvelope.decay_speed = down
          ? std::min<std::uint8_t>(releaseSpeed & 0x7fU, sustainReleaseSpeed)
          : releaseSpeed;
    }
  }

  void setSostenuto(const std::uint8_t channel, const bool down) noexcept {
    auto& state = channels_[channel];
    if (state.sostenuto == down) return;
    state.sostenuto = down;
    for (auto& voice : voices_) {
      if (!voice.active || voice.channel != channel ||
          !voice.hasSoftwareReferenceOboeEnvelope) continue;
      if (down) {
        voice.capturedBySostenuto = voice.keyDown;
      } else if (voice.capturedBySostenuto) {
        voice.capturedBySostenuto = false;
        // Keep a per-voice hold through CC123. The original shared pending
        // flag can strand this voice after both pedals have been released.
        if (!voice.keyDown && !voice.heldBySustain) beginRelease(voice);
      }
    }
  }

  void applyMidi(const RenderEvent& event) noexcept {""")
    change("""        case 1U: {
          state.modulation = value;
          state.modulationReceived = true;
          const auto depth = mu10_experimental_oboe_pitch_depth(value);
          for (const auto& voice : voices_) {
            if (voice.active && voice.channel == channel &&
                voice.hasSoftwareReferenceOboeEnvelope)
              mu10_experimental_lfo_set_pitch_depth(&lfos_[voice.lfoSlot], depth);
          }
          break;
        }""",
           """        case 1U: setModulation(channel, value); break;""")
    change("  void applyMidi(const RenderEvent& event) noexcept {",
           """  void setModulation(const std::uint8_t channel, const std::uint8_t value) noexcept {
    auto& state = channels_[channel];
    state.modulation = value;
    state.modulationReceived = true;
    const auto depth = mu10_experimental_oboe_pitch_depth(value);
    for (const auto& voice : voices_) {
      if (voice.active && voice.channel == channel && voice.hasSoftwareReferenceOboeEnvelope)
        mu10_experimental_lfo_set_pitch_depth(&lfos_[voice.lfoSlot], depth);
    }
  }

  void applyMidi(const RenderEvent& event) noexcept {""")
    change("          state.rpnSelected = false;\n          setSustain(channel, false);",
           """          state.rpnSelected = false;
          if (state.modulationReceived) setModulation(channel, 0U);
          setSustain(channel, false);
          setSostenuto(channel, false);""")


def adapt_oboe_envelopes(change):
    change('#include "qnd_mu10_generated.h"\n',
           '#include "qnd_mu10_generated.h"\n#include "Mu10OboeControls.h"\n')
    change("class PianoInstance final : public EngineInstance {",
           "class PianoInstance final : public EngineInstance, public qnd::PatchControlEngine {")
    change("  std::uint8_t softwareReferenceOboeNoteOffDecayLevelByte{};\n",
           """  std::uint8_t softwareReferenceOboeNoteOffDecayLevelByte{};
  std::uint8_t oboeReleaseRate{};
""")
    change("  bool rpnSelected{};\n", """  std::uint8_t nrpnMsb{127U};
  std::uint8_t nrpnLsb{127U};
  std::uint8_t oboeAttack{64U};
  std::uint8_t oboeRelease{64U};
  bool rpnSelected{};
""")
    change("  RenderStatus render(RenderBlock block) noexcept override {",
           """  qnd::PatchControlProfile patchControlProfile(int bankMsb, int bankLsb,
                                                int program) const override {
    if (bankMsb == 0 && bankLsb == 0 && program == 68)
      return qnd::mu10::oboeControlProfile(zoneIndexByProgramKey_[68U][0U] != kInvalidZoneIndex);
    return {};
  }

  void setPatchShape(const qnd::PatchShape& shape) noexcept override {
    oboeAttackOffset_ = qnd::mu10::oboePanelOffset(shape[qnd::PatchControl::tvaAttack]);
    const auto releaseOffset = qnd::mu10::oboePanelOffset(shape[qnd::PatchControl::tvaRelease]);
    if (oboeReleaseOffset_ == releaseOffset) return;
    oboeReleaseOffset_ = releaseOffset;
    for (auto& voice : voices_) refreshOboeRelease(voice);
  }

  RenderStatus render(RenderBlock block) noexcept override {""")
    change("  static void beginRelease(Voice& voice) noexcept {",
           """  std::uint8_t oboeReleaseRateFor(const Voice& voice) const noexcept {
    const auto value = qnd::mu10::oboeControlValue(channels_[voice.channel].oboeRelease,
                                                  oboeReleaseOffset_);
    return qnd::mu10::oboeRelease(voice.softwareReferenceOboeNoteOffDecaySpeedByte, value);
  }

  void refreshOboeRelease(Voice& voice) noexcept {
    if (!voice.active || !voice.hasSoftwareReferenceOboeEnvelope ||
        channels_[voice.channel].sustain) return;
    voice.oboeReleaseRate = oboeReleaseRateFor(voice);
    if (voice.keyDown || voice.heldBySustain || voice.capturedBySostenuto ||
        voice.oboeEnvelope.mode != MU10_EXPERIMENTAL_ENVELOPE_DECAY) return;
    // Firmware service writes use the running rate, preserving attenuation.
    voice.oboeEnvelope.decay_speed = voice.oboeReleaseRate;
  }

  void setOboeRelease(const std::uint8_t channel, const std::uint8_t value) noexcept {
    auto& state = channels_[channel];
    if (state.oboeRelease == value) return;
    state.oboeRelease = value;
    for (auto& voice : voices_)
      if (voice.channel == channel) refreshOboeRelease(voice);
  }

  void beginRelease(Voice& voice) noexcept {""")
    change("          voice.softwareReferenceOboeNoteOffDecaySpeedByte,\n",
           "          static_cast<std::uint8_t>(voice.oboeReleaseRate | 0x80U),\n")
    change("      const auto& oboeZone = zone;\n",
           """      const auto& oboeZone = zone;
      const auto attackValue = qnd::mu10::oboeControlValue(channels_[channel].oboeAttack,
                                                          oboeAttackOffset_);
      const auto attack = qnd::mu10::oboeAttack(oboeZone.softwareReferenceOboeAttackLevelByte != 0,
                                                attackValue);
""")
    change("""              oboeZone.softwareReferenceOboeAttackSpeedByte,
              oboeZone.softwareReferenceOboeAttackLevelByte,""",
           """              attack.speed, attack.level,""")
    change("""      newVoice.softwareReferenceOboeNoteOffDecaySpeedByte =
          oboeZone.softwareReferenceOboeNoteOffDecaySpeedByte;""",
           """      newVoice.softwareReferenceOboeNoteOffDecaySpeedByte =
          oboeZone.softwareReferenceOboeNoteOffDecaySpeedByte;
      newVoice.oboeReleaseRate = oboeReleaseRateFor(newVoice);""")
    change("""      const auto releaseSpeed = voice.softwareReferenceOboeNoteOffDecaySpeedByte;
      voice.oboeEnvelope.decay_speed = down
          ? std::min<std::uint8_t>(releaseSpeed & 0x7fU, sustainReleaseSpeed)
          : releaseSpeed;""",
           """      if (down) {
        voice.oboeEnvelope.decay_speed =
            std::min<std::uint8_t>(voice.oboeEnvelope.decay_speed & 0x7fU, sustainReleaseSpeed);
      } else {
        refreshOboeRelease(voice);
      }""")
    change("""        case 6U:
          if (state.rpnSelected && state.rpnMsb == 0U && state.rpnLsb == 0U)
            state.bendRange = std::min<std::uint8_t>(value, 24U);
          break;
        case 98U:
        case 99U: state.rpnSelected = false; break;""",
           """        case 6U:
          if (state.rpnSelected && state.rpnMsb == 0U && state.rpnLsb == 0U)
            state.bendRange = std::min<std::uint8_t>(value, 24U);
          else if (!state.rpnSelected && state.nrpnMsb == 1U) {
            if (state.nrpnLsb == 99U) state.oboeAttack = value;
            if (state.nrpnLsb == 102U) setOboeRelease(channel, value);
          }
          break;
        case 72U: setOboeRelease(channel, value); break;
        case 73U: state.oboeAttack = value; break;
        case 96U:
        case 97U:
          if (state.rpnSelected && state.rpnMsb == 0U && state.rpnLsb == 0U) {
            const auto next = state.bendRange + (data == 96U ? 1 : -1);
            state.bendRange = static_cast<std::uint8_t>(std::clamp(next, 0, 24));
          }
          break;
        case 98U: state.nrpnLsb = value; state.rpnSelected = false; break;
        case 99U: state.nrpnMsb = value; state.rpnSelected = false; break;""")
    change("          state.rpnMsb = state.rpnLsb = 127U;\n",
           """          state.rpnMsb = state.rpnLsb = 127U;
          state.nrpnMsb = state.nrpnLsb = 127U;
""")
    change("  double oboeEnvelopeClockPhase_{};\n",
           """  int oboeAttackOffset_{};
  int oboeReleaseOffset_{};
  double oboeEnvelopeClockPhase_{};
""")


def adapt_oboe_filter(change):
    change("  std::uint8_t oboeRelease{64U};\n", """  std::uint8_t oboeRelease{64U};
  std::uint8_t oboeCutoff{64U};
  std::uint8_t oboeResonance{64U};
  bool oboeSoftPedal{};
""")
    change("  mu10_experimental_filter_state filter{};\n",
           """  mu10_experimental_filter_state filter{};
  qnd::mu10::OboeFilterRelease oboeFilterRelease;
  std::uint8_t oboeFilterVelocity{};
  std::uint16_t oboeOriginalCutoff{};
  std::uint16_t oboeCutoffTarget{};
  std::uint8_t oboeCutoffValue{64U};
  std::uint32_t oboeCutoffTransitionTicks{};
""")
    change("""    if (oboeReleaseOffset_ == releaseOffset) return;
    oboeReleaseOffset_ = releaseOffset;
    for (auto& voice : voices_) refreshOboeRelease(voice);""",
           """    if (oboeReleaseOffset_ != releaseOffset) {
      oboeReleaseOffset_ = releaseOffset;
      for (auto& voice : voices_) refreshOboeRelease(voice);
    }
    const auto cutoffOffset = qnd::mu10::oboePanelOffset(shape[qnd::PatchControl::cutoff]);
    const auto resonanceOffset = qnd::mu10::oboePanelOffset(shape[qnd::PatchControl::resonance]);
    if (oboeCutoffOffset_ == cutoffOffset && oboeResonanceOffset_ == resonanceOffset) return;
    oboeCutoffOffset_ = cutoffOffset;
    oboeResonanceOffset_ = resonanceOffset;
    for (auto& voice : voices_)
      if (voice.active && voice.hasSoftwareReferenceOboeEnvelope) refreshOboeFilter(voice);
""".rstrip())
    change("""            : static_cast<std::int32_t>(filterInput) * 64;
        float decodedLeft;""",
           """            : static_cast<std::int32_t>(filterInput) * 64;
        if (voice.hasSoftwareReferenceOboeEnvelope)
          advanceOboeCutoff(voice, referenceTicks);
        float decodedLeft;""")
    change("""    if (filterStatus != MU10_EXPERIMENTAL_FILTER_OK)
      return;
    if (newVoice.hasSoftwareReferenceOboeEnvelope) {
      auto& lfo""",
           """    if (filterStatus != MU10_EXPERIMENTAL_FILTER_OK)
      return;
    if (newVoice.hasSoftwareReferenceOboeEnvelope) {
      newVoice.oboeOriginalCutoff = newVoice.filter.k & 0x07ffU;
      refreshOboeFilter(newVoice, true);
      auto& lfo""")
    change("          voice.softwareReferenceOboeNoteOffDecayLevelByte);\n",
           """          voice.softwareReferenceOboeNoteOffDecayLevelByte);
      voice.oboeFilterRelease.start(voice.oboeFilterVelocity);
""")
    change("""    const auto filterStatus = zone.softwareReferenceOboeQkOffsetsByKey.empty()
        ? mu10_experimental_filter_init(&newVoice.filter, velocity)
        : mu10_experimental_filter_init_oboe(
              &newVoice.filter, velocity,""",
           """    newVoice.oboeFilterVelocity = newVoice.hasSoftwareReferenceOboeEnvelope
        ? qnd::mu10::oboeFilterVelocity(velocity, channels_[channel].oboeSoftPedal) : velocity;
    const auto filterStatus = zone.softwareReferenceOboeQkOffsetsByKey.empty()
        ? mu10_experimental_filter_init(&newVoice.filter, velocity)
        : mu10_experimental_filter_init_oboe(
              &newVoice.filter, newVoice.oboeFilterVelocity,""")
    change("  void setOboeRelease(const std::uint8_t channel, const std::uint8_t value) noexcept {",
           """  void refreshOboeFilter(Voice& voice, const bool starting = false) const noexcept {
    const auto& channel = channels_[voice.channel];
    const auto cutoff = qnd::mu10::oboeControlValue(channel.oboeCutoff, oboeCutoffOffset_);
    const auto resonance = qnd::mu10::oboeControlValue(channel.oboeResonance, oboeResonanceOffset_);
    const auto word = qnd::mu10::oboeFilterWord(
        voice.oboeOriginalCutoff, voice.key >= 87U, cutoff, resonance,
        voice.oboeFilterRelease.cutoffOffset());
    voice.filter.q = qnd::mu10::oboeFilterResonance(word);
    voice.oboeCutoffTarget = static_cast<std::uint16_t>((word & 0x07ffU) | 0x0800U);
    if (starting) {
      voice.filter.k = voice.oboeCutoffTarget;
    } else if (cutoff != voice.oboeCutoffValue) {
      // Firmware keeps 0x41 for 64 rotating service writes. The XG Oboe
      // captures span about 29,300 model samples. QnD uses that duration
      // instead of emulating the firmware's variable service cadence.
      voice.oboeCutoffTransitionTicks = 29300U;
    }
    voice.oboeCutoffValue = cutoff;
  }

  void advanceOboeCutoff(Voice& voice, const unsigned referenceTicks) const noexcept {
    auto& coefficient = voice.filter.k;
    auto& remaining = voice.oboeCutoffTransitionTicks;
    const auto firstTick = oboeSampleCounter_ - referenceTicks;
    for (unsigned tick = 0; tick < referenceTicks; ++tick) {
      if (coefficient == voice.oboeCutoffTarget && !voice.oboeFilterRelease.running()) break;
      // Move only the cutoff target on a filter-envelope service. The
      // current sample has already used the old live coefficient and filter
      // history. A pedal re-press only retargets the separate TVA.
      if (voice.oboeFilterRelease.advance()) refreshOboeFilter(voice);
      if (coefficient != voice.oboeCutoffTarget &&
          qnd::mu10::oboeCutoffStepDue(firstTick + tick, tick < remaining))
        coefficient = static_cast<std::uint16_t>(
            coefficient + (coefficient < voice.oboeCutoffTarget ? 1 : -1));
    }
    remaining -= std::min(remaining, referenceTicks);
  }

  void setOboeFilterControl(const std::uint8_t channel, const bool cutoff,
                            const std::uint8_t value) noexcept {
    auto& state = channels_[channel];
    auto& control = cutoff ? state.oboeCutoff : state.oboeResonance;
    if (control == value) return;
    control = value;
    for (auto& voice : voices_)
      if (voice.active && voice.channel == channel && voice.hasSoftwareReferenceOboeEnvelope)
        refreshOboeFilter(voice);
  }

  void setOboeRelease(const std::uint8_t channel, const std::uint8_t value) noexcept {""")
    change("            if (state.nrpnLsb == 99U) state.oboeAttack = value;\n",
           """            if (state.nrpnLsb == 32U || state.nrpnLsb == 33U)
              setOboeFilterControl(channel, state.nrpnLsb == 32U, value);
            if (state.nrpnLsb == 99U) state.oboeAttack = value;
""")
    change("        case 72U: setOboeRelease(channel, value); break;\n",
           """        case 67U: state.oboeSoftPedal = value >= 64U; break;
        case 71U:
        case 74U: setOboeFilterControl(channel, data == 74U, value); break;
        case 72U: setOboeRelease(channel, value); break;
""")
    change("          setSostenuto(channel, false);\n",
           """          setSostenuto(channel, false);
          if (value == 0U) state.oboeSoftPedal = false;
""")
    change("  int oboeReleaseOffset_{};\n", """  int oboeReleaseOffset_{};
  int oboeCutoffOffset_{};
  int oboeResonanceOffset_{};
""")


def adapt_oboe_portamento(change):
    change("  bool sostenuto{};\n", """  bool sostenuto{};
  bool oboePortamentoEnabled{};
  std::uint8_t oboePortamentoTime{};
  std::uint8_t lastOboeKey{60U};
""")
    change("  std::uint64_t stepQ32{};\n",
           """  std::uint64_t stepQ32{};
  qnd::mu10::OboePortamento oboePortamento;
""")
    change("""  std::uint64_t pitchStep(const std::uint8_t key, const std::uint16_t zoneIndex,
                          const ChannelState& channel) const noexcept {
    const auto& zone = asset_->zones[zoneIndex];
    const auto stepIndex = static_cast<std::size_t>(key - zone.firstKey);
    const double adjusted = static_cast<double>(zonePitchStepsQ32_[zoneIndex][stepIndex]) *
                            (zone.applySoftwareReferenceOboeEnvelope
                                 ? channel.oboeBendRatio : bendRatios_[channel.bend]);""",
           """  std::uint64_t pitchStep(const Voice& voice, const ChannelState& channel) const noexcept {
    const auto& zone = asset_->zones[voice.zoneIndex];
    const auto stepIndex = static_cast<std::size_t>(voice.key - zone.firstKey);
    auto ratio = zone.applySoftwareReferenceOboeEnvelope
        ? channel.oboeBendRatio : bendRatios_[channel.bend];
    const auto glide = voice.oboePortamento.pitchUnits();
    // Apply the observed displacement to QnD's existing settled destination
    // pitch. Bend and LFO remain available while a voice glides.
    if (glide != 0) ratio *= std::exp2(glide / 1200.0);
    const double adjusted = static_cast<double>(zonePitchStepsQ32_[voice.zoneIndex][stepIndex]) * ratio;""")
    change("    newVoice.stepQ32 = pitchStep(key, zoneIndex, channels_[channel]);\n", "")
    change("    *selected = newVoice;",
           """    auto& state = channels_[channel];
    if (newVoice.hasSoftwareReferenceOboeEnvelope) {
      if (state.oboePortamentoEnabled)
        newVoice.oboePortamento.start(state.lastOboeKey, key, state.oboePortamentoTime);
      state.lastOboeKey = key;
    }
    newVoice.stepQ32 = pitchStep(newVoice, state);
    *selected = newVoice;""")
    change("              voice.stepQ32 = pitchStep(voice.key, voice.zoneIndex, state);",
           "              voice.stepQ32 = pitchStep(voice, state);")
    change("          voice.stepQ32 = pitchStep(voice.key, voice.zoneIndex, state);",
           "          voice.stepQ32 = pitchStep(voice, state);")
    change("""        voice.oboeEnvelopeOutputLevel = mu10_experimental_envelope_step(""",
           """        const auto& state = channels_[voice.channel];
        if (voice.oboePortamento.advance(state.oboePortamentoTime))
          voice.stepQ32 = pitchStep(voice, state);
        voice.oboeEnvelopeOutputLevel = mu10_experimental_envelope_step(""")
    change("""    if (kind == 0xc0U) {
      channels_[channel].program = data;""", """    if (kind == 0xc0U) {
      auto& state = channels_[channel];
      // PreparedLayer reasserts the same program after CC121. A real program
      // change reseeds the remembered key, while this reassertion does not.
      if (state.program != data) state.lastOboeKey = 60U;
      state.program = data;""")
    change("        case 7U: state.volume = value; break;\n", """        case 5U: state.oboePortamentoTime = value; break;
        case 7U: state.volume = value; break;
""")
    change("        case 64U: setSustain(channel, value >= 64U); break;\n",
           """        case 64U: setSustain(channel, value >= 64U); break;
        case 65U: state.oboePortamentoEnabled = value >= 64U; break;
""")
    change("          state.oboeBendRatio = 1.0;\n", """          state.oboeBendRatio = 1.0;
          if (value == 0U) state.oboePortamentoEnabled = false;
""")


def adapt_oboe_pan(change):
    # The thresholds reproduce the ordinary Oboe pan operands and table reads.
    # The isolated held-note stereo trace establishes mix-before-slew order.
    change("struct ChannelState {", """// First index producing each nonzero nibble in the ordinary part-pan table.
// The Oboe's element pan is centered. Only MIDI CC10 uses this mapping.
std::uint8_t oboePanByte(const std::uint8_t value) noexcept {
  constexpr std::array<std::uint8_t, 15> thresholds{
      34U, 57U, 71U, 81U, 89U, 96U, 101U, 105U,
      109U, 112U, 114U, 116U, 118U, 122U, 126U};
  const auto nibble = [&](const unsigned index) {
    return static_cast<unsigned>(std::upper_bound(thresholds.begin(), thresholds.end(),
                                                   index) - thresholds.begin());
  };
  const auto index = value < 2U ? 0U : static_cast<unsigned>(value);
  return static_cast<std::uint8_t>((nibble(index) << 4U) | nibble(127U - index));
}

struct ChannelState {""")
    change("  std::uint8_t softwareReferenceOboePanByte{};\n", "")
    change("  std::uint16_t softwareReferenceOboePanRightAttenuation{};\n",
           """  std::uint16_t softwareReferenceOboePanRightAttenuation{};
  std::uint16_t oboePanLeftTarget{};
  std::uint16_t oboePanRightTarget{};
""")
    change("      advanceOboeEnvelopeClock();",
           "      const auto referenceTicks = advanceOboeEnvelopeClock();")
    change("  void advanceOboeEnvelopeClock() noexcept {",
           """  unsigned advanceOboeEnvelopeClock() noexcept {
    unsigned ticks = 0U;""")
    change("""      ++oboeSampleCounter_;
      oboeEnvelopeClockPhase_ -= sampleRate_;
    }
  }""", """      ++oboeSampleCounter_;
      ++ticks;
      oboeEnvelopeClockPhase_ -= sampleRate_;
    }
    return ticks;
  }""")
    change("""        left += decodedLeft * controls * leftPan;
        right += decodedRight * controls * rightPan;""",
           """        if (voice.hasSoftwareReferenceOboeEnvelope) {
          left += decodedLeft * controls;
          right += decodedRight * controls;
          // The model mixes with the current pan before stepping to the target.
          const auto advance = [referenceTicks](const int current, const int target) {
            const auto ticks = static_cast<int>(referenceTicks);
            return static_cast<std::uint16_t>(current + std::clamp(target - current, -ticks, ticks));
          };
          voice.softwareReferenceOboePanLeftAttenuation = advance(
              voice.softwareReferenceOboePanLeftAttenuation, voice.oboePanLeftTarget);
          voice.softwareReferenceOboePanRightAttenuation = advance(
              voice.softwareReferenceOboePanRightAttenuation, voice.oboePanRightTarget);
        } else {
          left += decodedLeft * controls * leftPan;
          right += decodedRight * controls * rightPan;
        }""")
    change("""      newVoice.softwareReferenceOboePanByte = kObservedOboePanByte;
      if (mu10_experimental_pan_attenuation(
              newVoice.softwareReferenceOboePanByte,
              &newVoice.softwareReferenceOboePanLeftAttenuation,
              &newVoice.softwareReferenceOboePanRightAttenuation) !=
          MU10_EXPERIMENTAL_PAN_OK) {
        return;
      }""", """      setOboePanTarget(newVoice, channels_[channel].pan);
      newVoice.softwareReferenceOboePanLeftAttenuation = newVoice.oboePanLeftTarget;
      newVoice.softwareReferenceOboePanRightAttenuation = newVoice.oboePanRightTarget;""")
    change("  void setSustain(const std::uint8_t channel, const bool down) noexcept {",
           """  static void setOboePanTarget(Voice& voice, const std::uint8_t pan) noexcept {
    const auto packed = pan == 64U ? kObservedOboePanByte : oboePanByte(pan);
    mu10_experimental_pan_attenuation(packed, &voice.oboePanLeftTarget, &voice.oboePanRightTarget);
  }

  void setPan(const std::uint8_t channel, const std::uint8_t value) noexcept {
    channels_[channel].pan = value;
    for (auto& voice : voices_) {
      if (voice.active && voice.channel == channel && voice.hasSoftwareReferenceOboeEnvelope)
        setOboePanTarget(voice, value);
    }
  }

  void setSustain(const std::uint8_t channel, const bool down) noexcept {""")
    change("        case 10U: state.pan = value; break;",
           "        case 10U: setPan(channel, value); break;")
    change("          state.pan = 64U;", "          setPan(channel, 64U);")


def adapt(text):
    def change(old, new):
        nonlocal text
        text = replace_once(text, old, new)

    change('#include "mu10_experimental_backend.h"\n',
           '#include "mu10_experimental_backend.h"\n#include "qnd_mu10_generated.h"\n')
    change("#include <memory>\n", "#include <memory>\n#include <ostream>\n#include <stdexcept>\n")
    change("class PianoInstance final", """struct OwnedOboeWave {
  std::vector<float> first;
  std::vector<float> carried;
};
using GeneratedOboePlanes = std::vector<OwnedOboeWave>;

class PianoInstance final""")
    change("""                const double sampleRate, const std::uint32_t maximumBlockSize)
      : asset_(std::move(asset)), sampleRate_(sampleRate),""",
           """                const double sampleRate, const std::uint32_t maximumBlockSize,
                std::shared_ptr<const GeneratedOboePlanes> generated = {})
      : asset_(std::move(asset)), generated_(std::move(generated)), sampleRate_(sampleRate),""")
    change("""        const bool hasSteadyLoop =
            zone.steadyLoopSamples.size() == loopLength;""",
           """        const auto* generatedWave = generated_ != nullptr ? &(*generated_)[voice.zoneIndex] : nullptr;
        const auto firstSize = generatedWave != nullptr ? generatedWave->first.size() : zone.samples.size();
        const auto carriedSize = generatedWave != nullptr ? generatedWave->carried.size() : zone.steadyLoopSamples.size();
        const bool hasSteadyLoop = carriedSize == loopLength;""")
    change("wrappedIndex + 1U < zone.samples.size()", "wrappedIndex + 1U < firstSize")
    change(NATIVE_FILTER_INPUT, GENERATED_FILTER_INPUT)
    # Generated models validate their immutable float planes before admission.
    # The legacy validator expects PCM in the separate int16 planes.
    change("if (!asset_ || !validPianoAsset(*asset_) ||",
           "if (!asset_ || (!generated_ && !validPianoAsset(*asset_)) ||")
    change("  std::shared_ptr<const PianoPcmAsset> asset_;\n",
           "  std::shared_ptr<const PianoPcmAsset> asset_;\n"
           "  std::shared_ptr<const GeneratedOboePlanes> generated_;\n")
    change("""                            std::shared_ptr<const PianoPcmAsset> piano)
      : descriptor_(std::move(descriptor)), roms_(std::move(roms)),
        piano_(std::move(piano)) {}""",
           """                            std::shared_ptr<const PianoPcmAsset> piano,
                            std::shared_ptr<const GeneratedOboePlanes> generated = {})
      : descriptor_(std::move(descriptor)), roms_(std::move(roms)),
        piano_(std::move(piano)), generated_(std::move(generated)) {}""")
    change("    return roms_->fingerprints();",
           "    return roms_ ? roms_->fingerprints() : std::span<const RomFingerprint>{};")
    change("""    return piano_;
  }
private:""",
           """    return piano_;
  }
  [[nodiscard]] std::shared_ptr<const GeneratedOboePlanes> generated() const noexcept {
    return generated_;
  }
private:""")
    change("  std::shared_ptr<const PianoPcmAsset> piano_;\n",
           "  std::shared_ptr<const PianoPcmAsset> piano_;\n"
           "  std::shared_ptr<const GeneratedOboePlanes> generated_;\n")
    change("""return {std::make_unique<PianoInstance>(experimental->piano(), sampleRate,
                                            maximumBlockSize), {}};""",
           """return {std::make_unique<PianoInstance>(experimental->piano(), sampleRate,
                                            maximumBlockSize, experimental->generated()), {}};""")
    change("std::unique_ptr<gehenna::adel::Backend> createBackend() {",
           ADAPTER + "std::unique_ptr<gehenna::adel::Backend> createBackend() {")
    adapt_oboe_range(change)
    adapt_oboe_controllers(change)
    adapt_oboe_envelopes(change)
    adapt_oboe_pan(change)
    adapt_oboe_filter(change)
    adapt_oboe_portamento(change)
    return text


def write_changed(path, text):
    contents = text.encode("utf-8")
    if not path.is_file() or path.read_bytes() != contents:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(contents)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.output.resolve().is_relative_to(args.source.resolve()):
        parser.error("Generated files must be outside the pinned MU-10 source")
    try:
        data = (args.source / BACKEND).read_bytes()
        if hashlib.sha256(data).hexdigest() != BACKEND_SHA256:
            raise ValueError("MU-10 source does not match the pinned v6 backend")
        generated = adapt(data.decode("utf-8").replace("\r\n", "\n"))
        write_changed(args.output / BACKEND, generated)
        write_changed(args.output / "include/qnd_mu10_generated.h", HEADER)
    except (OSError, ValueError) as error:
        parser.exit(1, f"MU-10 generated playback preparation failed: {error}\n")


if __name__ == "__main__":
    main()
