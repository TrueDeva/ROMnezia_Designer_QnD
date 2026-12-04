#include "mu10_experimental_pitch.h"

uint32_t mu10_mame_swp00_pitch_step_q15(const uint16_t pitch_word) {
  const uint32_t exponent_nibble = (uint32_t)(pitch_word >> 12U);
  const int32_t exponent = exponent_nibble < 8U
                               ? (int32_t)exponent_nibble
                               : (int32_t)exponent_nibble - 16;
  const int32_t shift = 8 + exponent;
  const uint32_t mantissa = (uint32_t)pitch_word & UINT32_C(0x0fff);
  if (shift < 0 || shift > 15) return 0;
  return (mantissa << (uint32_t)shift) >> 4U;
}
