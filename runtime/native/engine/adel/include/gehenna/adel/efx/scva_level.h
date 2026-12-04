#pragma once

#include "gehenna/adel/efx/scva_level_curve.h"

#include <cstdint>

namespace gehenna::adel::efx {

/* Shared 7-bit Level programmer recovered from the admitted SCVA paths.
 * Raw zero is SCCore's anti-denormal floor; the remaining values are the
 * measured 1/128 quantized numerator map.  This helper is for the portable
 * ADEL effective-Level seam and does not claim a universal SCCore controller
 * target or polarity law. */
[[nodiscard]] constexpr float scva_level_coefficient(
    std::uint8_t rawLevel) noexcept {
  if (rawLevel > 127U) rawLevel = 127U;
  if (rawLevel == 0U) return 1.0e-5F;
  return static_cast<float>(gehenna_scva_level_curve_q7[rawLevel]) / 128.0F;
}

} // namespace gehenna::adel::efx
