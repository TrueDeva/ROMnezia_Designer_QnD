#include "gehenna/adel/yamaha_mu10_transform.h"

#include <string.h>

enum { MU10_CONTROL_SIZE = 524288 };

static int marker_matches_transformed_view(const uint8_t* raw, size_t size,
                                           size_t transformed_offset,
                                           const uint8_t* marker,
                                           size_t marker_size) {
  size_t index;
  if (transformed_offset > size || marker_size > size - transformed_offset)
    return 0;
  for (index = 0; index < marker_size; ++index) {
    if (raw[(transformed_offset + index) ^ 1U] != marker[index]) return 0;
  }
  return 1;
}

gehenna_adel_mu10_transform_status gehenna_adel_mu10_transform_control_rom(
    const uint8_t* raw, const size_t raw_size, uint8_t* output,
    const size_t output_capacity) {
  static const uint8_t marker[] = "Ver0.05 94-Nov-24";
  size_t offset;
  size_t index;
  int found = 0;

  if (raw == NULL || output == NULL || raw == output)
    return GEHENNA_ADEL_MU10_TRANSFORM_INVALID_ARGUMENT;
  if (raw_size != (size_t)MU10_CONTROL_SIZE)
    return GEHENNA_ADEL_MU10_TRANSFORM_INVALID_SIZE;
  if (output_capacity < (size_t)MU10_CONTROL_SIZE)
    return GEHENNA_ADEL_MU10_TRANSFORM_OUTPUT_TOO_SMALL;

  for (offset = 0; offset <= raw_size - (sizeof(marker) - 1U); ++offset) {
    if (marker_matches_transformed_view(raw, raw_size, offset, marker,
                                        sizeof(marker) - 1U)) {
      found = 1;
      break;
    }
  }
  if (!found) return GEHENNA_ADEL_MU10_TRANSFORM_MARKER_NOT_FOUND;

  for (index = 0; index < (size_t)MU10_CONTROL_SIZE; index += 2U) {
    output[index] = raw[index + 1U];
    output[index + 1U] = raw[index];
  }
  return GEHENNA_ADEL_MU10_TRANSFORM_OK;
}
