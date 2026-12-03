#ifndef ROMNEZIA_MU10_EXPERIMENTAL_PAN_H
#define ROMNEZIA_MU10_EXPERIMENTAL_PAN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum mu10_experimental_pan_status {
  MU10_EXPERIMENTAL_PAN_OK = 0,
  MU10_EXPERIMENTAL_PAN_INVALID_ARGUMENT = 1
} mu10_experimental_pan_status;

/* Decode the pinned MAME SWP00 PAN register byte into independent left and
 * right 12-bit attenuation values. This is software-reference behavior, not
 * a claim about physical SWP00 silicon. Outputs are unchanged on failure. */
mu10_experimental_pan_status mu10_experimental_pan_attenuation(
    uint8_t pan_byte, uint16_t* left_attenuation,
    uint16_t* right_attenuation);

#ifdef __cplusplus
}
#endif

#endif
