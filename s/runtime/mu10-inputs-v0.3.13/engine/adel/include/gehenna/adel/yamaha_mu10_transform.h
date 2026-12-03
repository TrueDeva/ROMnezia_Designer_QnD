#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum gehenna_adel_mu10_transform_status {
  GEHENNA_ADEL_MU10_TRANSFORM_OK = 0,
  GEHENNA_ADEL_MU10_TRANSFORM_INVALID_ARGUMENT = 1,
  GEHENNA_ADEL_MU10_TRANSFORM_INVALID_SIZE = 2,
  GEHENNA_ADEL_MU10_TRANSFORM_OUTPUT_TOO_SMALL = 3,
  GEHENNA_ADEL_MU10_TRANSFORM_MARKER_NOT_FOUND = 4
} gehenna_adel_mu10_transform_status;

/* Reversibly swaps adjacent bytes in the exact 512-KiB MU-10 v0.05 control
 * image after confirming its transformed ASCII build marker. Input and output
 * storage must not overlap. Rejections leave the output unchanged. */
gehenna_adel_mu10_transform_status gehenna_adel_mu10_transform_control_rom(
    const uint8_t* raw, size_t raw_size, uint8_t* output,
    size_t output_capacity);

#ifdef __cplusplus
}
#endif
