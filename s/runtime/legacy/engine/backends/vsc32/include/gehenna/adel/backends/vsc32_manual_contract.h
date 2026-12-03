#pragma once

#include "gehenna/adel/midi_state.h"

#include <cstdint>

namespace gehenna::adel::backends {

// The values are the documented VSC 3.2 Performance-page defaults captured
// from the owner-supplied UI.  They are an ADEL-facing contract, not a claim
// that the legacy UI or DirectSound output is part of the realtime backend.
using Vsc32PerformanceSettings = gehenna::adel::Vsc32PerformanceSettings;

struct Vsc32ManualSoundSetCount {
  const char* name{};
  std::uint16_t documentedSounds{};
  std::uint16_t generatedSounds{};
  std::uint8_t documentedDrumSets{};
  std::uint8_t generatedDrumSets{};

  [[nodiscard]] constexpr bool reconciled() const noexcept {
    return documentedSounds == generatedSounds &&
           documentedDrumSets == generatedDrumSets;
  }

  // A generated catalog may legitimately expose fewer selectable rows than
  // the product surface total.  This is the safe semantic reconciliation for
  // the two documented VSC count discrepancies; it does not erase the delta.
  [[nodiscard]] constexpr bool selectableCatalogBound() const noexcept {
    return documentedSounds > 0U && generatedSounds > 0U &&
           generatedSounds <= documentedSounds && documentedDrumSets > 0U &&
           generatedDrumSets == documentedDrumSets;
  }
};

inline constexpr Vsc32ManualSoundSetCount vsc32Sc88Count{
    "SC-88 Map Compatible Sound Set", 546, 544, 15, 15};
inline constexpr Vsc32ManualSoundSetCount vsc32Sc55Count{
    "SC-55 Map Compatible Sound Set", 354, 350, 10, 10};

// These are the manual's MIDI-implementation rows that must be represented by
// the native state reducer or explicitly reported unsupported.
struct Vsc32ManualMidiCoverage {
  bool channelPressure{true};
  bool hold1{true};
  bool portamento{true};
  bool sostenuto{true};
  bool portamentoControl{true};
  bool effectSends{true};
  bool modulation{true};
  bool volume{true};
  bool pan{true};
  bool expression{true};
  bool pitchBend{true};
  bool bankSelect{true};
  bool bankSelectLsb{true};
  bool dataEntry{true};
  bool nrpn{true};
  bool receiveMaskSelection{true};
  bool rpn{true};
  bool channelModes124To127{true};
  bool drumBankProgramRestriction{true};
  bool gm1SystemOn50MsGuard{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return channelPressure && hold1 && portamento && sostenuto &&
           portamentoControl && effectSends && modulation && volume && pan &&
           expression && pitchBend && bankSelect && bankSelectLsb &&
           dataEntry && nrpn && receiveMaskSelection && rpn &&
           channelModes124To127 && drumBankProgramRestriction &&
           gm1SystemOn50MsGuard;
  }
};

inline constexpr Vsc32ManualMidiCoverage vsc32ManualMidiCoverage{};

} // namespace gehenna::adel::backends
