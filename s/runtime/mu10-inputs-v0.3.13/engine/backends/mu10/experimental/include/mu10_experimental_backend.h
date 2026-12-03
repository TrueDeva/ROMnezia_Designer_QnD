#pragma once

#include "gehenna/adel/backend.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace romnezia::mu10::experimental {

struct PianoPcmZone final {
  std::vector<std::int16_t> samples;
  std::uint32_t loopStart{};
  std::uint32_t loopEnd{};
  // Fractional Q15 position adjustment on the MAME SWP00 loop transition.
  // This is software-reference metadata, not an asserted native-chip law.
  std::uint16_t softwareReferenceLoopAdjustmentQ15{};
  std::uint8_t program{};
  std::uint8_t firstKey{60U};
  std::uint8_t lastKey{60U};
  bool applySoftwareReferenceFilter{true};
  bool applySoftwareReferenceOboeEnvelope{};
  std::uint8_t softwareReferenceOboeAttackSpeedByte{0x7fU};
  std::uint8_t softwareReferenceOboeAttackLevelByte{};
  std::uint8_t softwareReferenceOboeDecaySpeedByte{0x22U};
  std::uint8_t softwareReferenceOboeDecayLevelByte{};
  std::uint8_t softwareReferenceOboeDrySendByte{};
  std::uint8_t softwareReferenceOboeNoteOffDecaySpeedByte{0xccU};
  std::uint8_t softwareReferenceOboeNoteOffDecayLevelByte{0xffU};
  // Pinned MAME-model decay-speed byte observed from firmware record +0x8A.
  std::uint8_t softwareReferenceDecaySpeedByte{0x3cU};
  std::vector<std::uint32_t> pitchStepsQ15{};
  // Non-empty only for Oboe zones: per-key offset from the captured
  // program-68 velocity Q/K curve. It uses the same key span as pitchStepsQ15.
  std::vector<std::int16_t> softwareReferenceOboeQkOffsetsByKey;
  std::vector<std::int8_t> softwareReferenceOboeGloOffsetsByKey;
  std::vector<std::int16_t> steadyLoopSamples;
};

struct PianoPcmAsset final {
  std::vector<PianoPcmZone> zones;
};

// Testable realtime renderer constructor. The asset is immutable and retained
// by shared ownership; all voice/controller state is allocated at creation.
[[nodiscard]] std::unique_ptr<gehenna::adel::EngineInstance> createPianoInstance(
    std::shared_ptr<const PianoPcmAsset> asset, double sampleRate,
    std::uint32_t maximumBlockSize);

// An opt-in software-reference experiment. It is intentionally not registered
// with the canonical ADEL backend catalog.
[[nodiscard]] std::unique_ptr<gehenna::adel::Backend> createBackend();

} // namespace romnezia::mu10::experimental
