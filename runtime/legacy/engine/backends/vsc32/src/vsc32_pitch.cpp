#include "gehenna/adel/backends/vsc32_pitch.h"

#include <algorithm>
#include <cmath>

namespace gehenna::adel::backends {

double vsc32StaticPitchCents(
    const Vsc32StaticPitchContext& context) noexcept {
  const auto key = static_cast<double>(
      std::clamp<int>(context.mappedKey, 0, 127));
  const auto coarse = static_cast<double>(
      static_cast<int>(context.partialCoarse) - 64);
  const auto fine = static_cast<double>(
      static_cast<int>(context.partialFine) - 64);
  const auto keyFollow = static_cast<double>(
      static_cast<int>(context.partialKeyFollow) - 64) * 0.1;
  const auto descriptorTuning =
      (static_cast<double>(context.waveInitialTuning) - 1024.0) * 0.1;
  return fine + descriptorTuning +
      (coarse + keyFollow * (key - 60.0) + 60.0 -
       static_cast<double>(context.waveRootKey)) * 100.0 +
      context.scaleTuningCents + context.tonePitchCurveCents;
}

double vsc32PitchRatio(const double pitchCents) noexcept {
  return std::exp2(std::clamp(pitchCents, -9600.0, 9600.0) / 1200.0);
}

} // namespace gehenna::adel::backends
