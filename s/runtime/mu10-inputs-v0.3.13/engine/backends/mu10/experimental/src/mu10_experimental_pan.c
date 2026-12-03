#include "mu10_experimental_pan.h"

#include <stddef.h>

static uint16_t attenuation_for_nibble(const uint8_t nibble) {
  return nibble == 0x0fU ? UINT16_C(0x0fff)
                         : (uint16_t)((uint16_t)nibble << 6U);
}

mu10_experimental_pan_status mu10_experimental_pan_attenuation(
    const uint8_t pan_byte, uint16_t* const left_attenuation,
    uint16_t* const right_attenuation) {
  if (left_attenuation == NULL || right_attenuation == NULL)
    return MU10_EXPERIMENTAL_PAN_INVALID_ARGUMENT;

  const uint8_t left_nibble = (uint8_t)((pan_byte >> 4U) & 0x0fU);
  const uint8_t right_nibble = (uint8_t)(pan_byte & 0x0fU);
  const uint16_t left = attenuation_for_nibble(left_nibble);
  const uint16_t right = attenuation_for_nibble(right_nibble);
  *left_attenuation = left;
  *right_attenuation = right;
  return MU10_EXPERIMENTAL_PAN_OK;
}
