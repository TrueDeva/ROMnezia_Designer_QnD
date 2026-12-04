#include "mu10_experimental_dpcm.h"

#include <limits.h>

static int32_t expanded_delta(const uint8_t input) {
  const uint32_t magnitude = input & 0x7fU;
  const uint32_t exponent = magnitude >> 5U;
  static const int32_t offsets[4] = {0, 0x20, 0x60, 0xe0};
  const int32_t base = (int32_t)(((magnitude & 0x1fU) << exponent) +
                                 (uint32_t)offsets[exponent]);
  if (input == 0x80U) return 0x88;
  return (input & 0x80U) != 0U ? -base : base;
}

void mu10_experimental_dpcm_reset(mu10_experimental_dpcm_state* const state) {
  if (state == NULL) return;
  state->previous = 0;
  state->current = 0;
  state->delta = 0;
}

mu10_experimental_dpcm_status mu10_experimental_dpcm_step(
    const uint8_t format, const uint8_t input,
    mu10_experimental_dpcm_state* const state, int16_t* const previous,
    int16_t* const current) {
  static const int32_t positive_limits[8] = {
      0x7fff, 0x7ffe, 0x7ffc, 0x7ff8, 0x7ff0, 0x7fe0, 0x7fc0, 0x7f80};
  if (state == NULL || previous == NULL || current == NULL)
    return MU10_EXPERIMENTAL_DPCM_INVALID_ARGUMENT;

  const uint32_t mode = format & 3U;
  const uint32_t scale = (format >> 2U) & 7U;
  int32_t delta = state->delta + expanded_delta(input);
  int32_t sample = state->current + delta * (int32_t)(1U << scale);
  state->previous = state->current;

  if (sample < -0x8000) {
    sample = -0x8000;
    delta = 0;
  } else if (sample > positive_limits[scale]) {
    sample = positive_limits[scale];
    delta = 0;
  }
  state->current = sample;

  switch (mode) {
    case 0U: delta = delta * 7 / 8; break;
    case 1U: delta = delta * 3 / 4; break;
    case 2U: delta /= 2; break;
    case 3U: delta = 0; break;
    default: return MU10_EXPERIMENTAL_DPCM_INVALID_ARGUMENT;
  }
  state->delta = delta;
  *previous = (int16_t)state->previous;
  *current = (int16_t)state->current;
  return MU10_EXPERIMENTAL_DPCM_OK;
}

mu10_experimental_dpcm_status mu10_experimental_dpcm_decode(
    const uint8_t format, const uint8_t* const bytes, const size_t byte_count,
    int16_t* const output, const size_t output_capacity) {
  if ((byte_count != 0U && bytes == NULL) || output == NULL ||
      byte_count == SIZE_MAX)
    return MU10_EXPERIMENTAL_DPCM_INVALID_ARGUMENT;
  if (output_capacity < byte_count + 1U)
    return MU10_EXPERIMENTAL_DPCM_INSUFFICIENT_CAPACITY;

  mu10_experimental_dpcm_state state;
  mu10_experimental_dpcm_reset(&state);
  output[0] = 0;
  for (size_t index = 0; index < byte_count; ++index) {
    int16_t ignored_previous = 0;
    int16_t current = 0;
    const mu10_experimental_dpcm_status status =
        mu10_experimental_dpcm_step(format, bytes[index], &state,
                                    &ignored_previous, &current);
    if (status != MU10_EXPERIMENTAL_DPCM_OK) return status;
    output[index + 1U] = current;
  }
  return MU10_EXPERIMENTAL_DPCM_OK;
}

static int same_state(const mu10_experimental_dpcm_state* const left,
                      const mu10_experimental_dpcm_state* const right) {
  return left->previous == right->previous && left->current == right->current &&
         left->delta == right->delta;
}

mu10_experimental_dpcm_status mu10_experimental_dpcm_decode_steady_loop(
    const uint8_t format, const uint8_t* const prefix,
    const size_t prefix_count, const uint8_t* const loop_bytes,
    const size_t loop_count, int16_t* const output,
    const size_t output_capacity) {
  if ((prefix_count != 0U && prefix == NULL) || loop_bytes == NULL ||
      loop_count == 0U || output == NULL || prefix_count > SIZE_MAX - loop_count)
    return MU10_EXPERIMENTAL_DPCM_INVALID_ARGUMENT;
  if (output_capacity < loop_count)
    return MU10_EXPERIMENTAL_DPCM_INSUFFICIENT_CAPACITY;

  mu10_experimental_dpcm_state state;
  mu10_experimental_dpcm_reset(&state);
  for (size_t index = 0U; index < prefix_count; ++index) {
    int16_t previous = 0;
    int16_t current = 0;
    const mu10_experimental_dpcm_status status = mu10_experimental_dpcm_step(
        format, prefix[index], &state, &previous, &current);
    if (status != MU10_EXPERIMENTAL_DPCM_OK) return status;
  }
  for (size_t index = 0U; index < loop_count; ++index) {
    int16_t previous = 0;
    int16_t current = 0;
    const mu10_experimental_dpcm_status status = mu10_experimental_dpcm_step(
        format, loop_bytes[index], &state, &previous, &current);
    if (status != MU10_EXPERIMENTAL_DPCM_OK) return status;
  }
  const mu10_experimental_dpcm_state loop_entry = state;

  for (size_t index = 0U; index < loop_count; ++index) {
    int16_t previous = 0;
    int16_t current = 0;
    const mu10_experimental_dpcm_status status = mu10_experimental_dpcm_step(
        format, loop_bytes[index], &state, &previous, &current);
    if (status != MU10_EXPERIMENTAL_DPCM_OK) return status;
  }
  if (!same_state(&state, &loop_entry))
    return MU10_EXPERIMENTAL_DPCM_UNSTABLE_LOOP;

  state = loop_entry;
  output[0] = (int16_t)loop_entry.current;
  for (size_t index = 0U; index + 1U < loop_count; ++index) {
    int16_t previous = 0;
    int16_t current = 0;
    const mu10_experimental_dpcm_status status = mu10_experimental_dpcm_step(
        format, loop_bytes[index], &state, &previous, &current);
    if (status != MU10_EXPERIMENTAL_DPCM_OK) return status;
    output[index + 1U] = current;
  }
  return MU10_EXPERIMENTAL_DPCM_OK;
}
