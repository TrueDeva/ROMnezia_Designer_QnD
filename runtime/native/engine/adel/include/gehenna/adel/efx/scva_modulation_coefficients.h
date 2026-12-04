#pragma once

/*
 * Coefficient programmer surface for SCVA Tremolo/Auto Pan.
 *
 * The values here are the stable cells used by the private processor
 * recurrence.  Dynamic controls are supplied by the measured rate/depth and
 * shelf tables; the remaining cells are fixed by the default programmer
 * image.  This is deliberately a small derived surface rather than a copy
 * of the proprietary coefficient arena.
 */

#include <stddef.h>
#include <stdint.h>

static inline void gehenna_scva_modulation_fill_coefficients(
    float *coefficients, size_t count, uint8_t wave, uint8_t rate,
    uint8_t depth, uint8_t low_eq, uint8_t high_eq, uint8_t level,
    const float *rate_coefficients, const float (*depth_coefficients)[2],
    float level_value, const float *low_shelf, const float *high_shelf) {
  const float guard = 1.0e-5f;
  if (coefficients == NULL || count < 0x177u || rate_coefficients == NULL ||
      depth_coefficients == NULL || low_shelf == NULL ||
      high_shelf == NULL)
    return;
  for (size_t i = 0; i < count; ++i) coefficients[i] = guard;

  (void)low_eq;
  (void)high_eq;
  (void)level;
  coefficients[0x000] = level_value;
  coefficients[0x001] = 0.9921875f;
  coefficients[0x003] = 3.96875f;
  coefficients[0x004] = 0.25f;
  coefficients[0x006] = 0.9921875f;
  coefficients[0x00a] = 0.9921875f;
  coefficients[0x00b] = 0.9921875f;
  coefficients[0x00c] = 1.0f;
  coefficients[0x00e] = 0.9980469f;
  coefficients[0x010] = 0.9980469f;
  coefficients[0x011] = 1.0f;
  coefficients[0x013] = -0.00390625f;
  coefficients[0x014] = 1.0f;
  coefficients[0x016] = -0.00390625f;
  coefficients[0x017] = 1.0f;
  coefficients[0x019] = guard;
  coefficients[0x01a] = guard;
  coefficients[0x01c] = 1.0f;
  coefficients[0x01e] = rate_coefficients[rate];
  coefficients[0x020] = 2.0f;
  coefficients[0x021] = 1.0f;
  coefficients[0x022] = -1.0f;

  coefficients[0x027] = 1.0f;
  coefficients[0x028] = -1.0f;
  coefficients[0x029] = -4.0f;
  coefficients[0x02b] = 2.0f;
  coefficients[0x034] = 2.0f;
  coefficients[0x036] = -1.0f;
  coefficients[0x03f] = 0.009765625f;
  coefficients[0x041] = 0.9902344f;

  coefficients[0x045] = 0.5f;
  coefficients[0x046] = 0.5f;
  coefficients[0x047] = 1.0f;
  coefficients[0x048] = 1.0f;
  coefficients[0x049] = depth_coefficients[depth][0];
  coefficients[0x04a] = depth_coefficients[depth][1];
  coefficients[0x04b] = depth_coefficients[depth][0];
  coefficients[0x04c] = depth_coefficients[depth][1];

  coefficients[0x053] = guard;
  coefficients[0x054] = 0.9921875f;
  coefficients[0x055] = guard;
  coefficients[0x056] = 0.9921875f;

  /* Waveform selects one of the four guarded envelope taps. */
  switch (wave) {
    case 0:
      coefficients[0x03a] = 1.0f;
      break;
    case 1:
      coefficients[0x037] = 1.0f;
      break;
    case 2:
      coefficients[0x03b] = 1.0f;
      break;
    case 3:
      coefficients[0x038] = 1.0f;
      break;
    case 4:
      coefficients[0x039] = 1.0f;
      break;
    default:
      break;
  }

  /* Modulation's shelf ordering is [B, A, C], unlike Stereo-EQ. */
  coefficients[0x05b] = low_shelf[1];
  coefficients[0x05d] = low_shelf[0];
  coefficients[0x05f] = low_shelf[2];
  coefficients[0x06b] = low_shelf[1];
  coefficients[0x06d] = low_shelf[0];
  coefficients[0x06f] = low_shelf[2];
  coefficients[0x061] = high_shelf[0];
  coefficients[0x063] = high_shelf[1];
  coefficients[0x065] = high_shelf[2];
  coefficients[0x071] = high_shelf[0];
  coefficients[0x073] = high_shelf[1];
  coefficients[0x075] = high_shelf[2];

  coefficients[0x170] = level_value;
  coefficients[0x171] = 0.9921875f;
  coefficients[0x173] = 3.96875f;
  coefficients[0x174] = 0.25f;
  coefficients[0x176] = 0.9921875f;
}
