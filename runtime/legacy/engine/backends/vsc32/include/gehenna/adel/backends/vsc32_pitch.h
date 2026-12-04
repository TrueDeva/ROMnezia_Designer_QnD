#pragma once

#include <cstdint>

namespace gehenna::adel::backends {

/** Full-rate PCM clock proved by the VSC.vxd loader/voice-producer join. */
inline constexpr double vsc32PcmClockHz = 44'100.0;

/** Inputs to the evidence-backed static VSC 3.2 note-pitch producer. */
struct Vsc32StaticPitchContext {
  std::uint8_t midiKey{};
  std::uint8_t mappedKey{};
  std::uint8_t partialCoarse{64U};
  std::uint8_t partialFine{64U};
  std::uint8_t partialKeyFollow{74U};
  std::uint8_t waveRootKey{60U};
  std::uint16_t waveInitialTuning{1024U};
  double scaleTuningCents{};
  double tonePitchCurveCents{};
};

/** Reproduce FUN_001AD7B0's static note equation in cents. */
[[nodiscard]] double vsc32StaticPitchCents(
    const Vsc32StaticPitchContext& context) noexcept;

/** Reproduce FUN_001B20A4's clamped cents-to-ratio conversion. */
[[nodiscard]] double vsc32PitchRatio(double pitchCents) noexcept;

} // namespace gehenna::adel::backends
