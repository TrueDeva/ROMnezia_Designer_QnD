#include "mu10_experimental_filter.h"

#include <limits.h>
#include <stddef.h>

/* Complete MAME software-reference table generated from the hash-bound
 * velocity sweep: keys 48, 60, and 72, bank 0/program 0. */
static const uint16_t qk_by_velocity[127] = {
    0x0536, 0x0536, 0x0536, 0x0536, 0x0536, 0x0546, 0x0546, 0x0546,
    0x0546, 0x0546, 0x0546, 0x0556, 0x0556, 0x0556, 0x0556, 0x0556,
    0x0566, 0x0566, 0x0566, 0x0566, 0x0576, 0x0576, 0x0576, 0x0576,
    0x0586, 0x0586, 0x0586, 0x0586, 0x0596, 0x0596, 0x0596, 0x0596,
    0x05A6, 0x05A6, 0x05A6, 0x05A6, 0x05B6, 0x05B6, 0x05B6, 0x05B6,
    0x05C6, 0x05C6, 0x05C6, 0x05C6, 0x05D6, 0x05D6, 0x05D6, 0x05D6,
    0x05E6, 0x05E6, 0x05F6, 0x05F6, 0x05F6, 0x05F6, 0x0606, 0x0606,
    0x0606, 0x0606, 0x0606, 0x0606, 0x0616, 0x0616, 0x0616, 0x0616,
    0x0626, 0x0626, 0x0636, 0x0636, 0x0636, 0x0636, 0x0646, 0x0646,
    0x0646, 0x0656, 0x0656, 0x0666, 0x0666, 0x0676, 0x0676, 0x0686,
    0x0686, 0x0696, 0x0696, 0x06A6, 0x06A6, 0x06B6, 0x06B6, 0x06C6,
    0x06C6, 0x06D6, 0x06E6, 0x06E6, 0x0EE6, 0x0EF6, 0x0EF6, 0x0F06,
    0x0F16, 0x0F16, 0x0F26, 0x0F36, 0x0F36, 0x0F56, 0x0F66, 0x0F76,
    0x0F86, 0x0F96, 0x17B6, 0x17C0, 0x17C0, 0x17C0, 0x17C0, 0x17C0,
    0x17C0, 0x17C0, 0x17C0, 0x17C0, 0x17C0, 0x17C0, 0x17C0, 0x17C0,
    0x1FC0, 0x1FC0, 0x1FC0, 0x1FC0, 0x1FC0, 0x1FC0, 0x1FC0
};

/* Captured from the 0x400400/0x400401 Oboe register pair at every
 * velocity, bank 0/program 68/key 68, then checked at all 61 keys. Velocity
 * 101 is 0x068A; the previous 0x069A entry was corrected from the full-key
 * sweep. Per-key deltas are supplied by the prepared zone. MAME reference,
 * not silicon law. */
static const uint16_t oboe_qk_by_velocity[127] = {
    0x060a, 0x060a, 0x060a, 0x060a, 0x060a, 0x060a, 0x060a, 0x060a,
    0x060a, 0x060a, 0x060a, 0x060a, 0x061a, 0x061a, 0x061a, 0x061a,
    0x061a, 0x061a, 0x061a, 0x061a, 0x061a, 0x061a, 0x061a, 0x061a,
    0x061a, 0x061a, 0x061a, 0x061a, 0x061a, 0x061a, 0x061a, 0x061a,
    0x061a, 0x061a, 0x061a, 0x061a, 0x061a, 0x061a, 0x062a, 0x062a,
    0x062a, 0x062a, 0x062a, 0x062a, 0x062a, 0x062a, 0x062a, 0x062a,
    0x062a, 0x062a, 0x063a, 0x063a, 0x063a, 0x063a, 0x063a, 0x063a,
    0x063a, 0x063a, 0x064a, 0x064a, 0x064a, 0x064a, 0x064a, 0x064a,
    0x064a, 0x064a, 0x064a, 0x064a, 0x065a, 0x065a, 0x065a, 0x065a,
    0x065a, 0x065a, 0x065a, 0x066a, 0x066a, 0x066a, 0x066a, 0x066a,
    0x066a, 0x066a, 0x066a, 0x066a, 0x066a, 0x067a, 0x067a, 0x067a,
    0x067a, 0x067a, 0x067a, 0x067a, 0x067a, 0x068a, 0x068a, 0x068a,
    0x068a, 0x068a, 0x068a, 0x068a, 0x068a, 0x069a, 0x069a, 0x069a,
    0x069a, 0x069a, 0x069a, 0x069a, 0x069a, 0x069a, 0x06aa, 0x06aa,
    0x06aa, 0x06aa, 0x06aa, 0x06aa, 0x06aa, 0x06aa, 0x06ba, 0x06ba,
    0x06ba, 0x06ba, 0x06ba, 0x06ba, 0x06ba, 0x06ba, 0x06ba
};

static int64_t arithmetic_shift_right(const int64_t value, const unsigned bits) {
  if (bits == 0U) return value;
  if (value >= 0) return value >> bits;
  return -1 - ((-1 - value) >> bits);
}

static int32_t clamp_int32(const int64_t value) {
  if (value > INT32_MAX) return INT32_MAX;
  if (value < INT32_MIN) return INT32_MIN;
  return (int32_t)value;
}

static mu10_experimental_filter_status initialize_qk(
    mu10_experimental_filter_state* const state, const uint16_t word) {
  if (state == NULL) return MU10_EXPERIMENTAL_FILTER_INVALID_ARGUMENT;
  const uint32_t q_code = ((uint32_t)word >> 11U) + 4U;
  const uint32_t q_exponent = q_code >> 3U;
  if (q_exponent > 4U) return MU10_EXPERIMENTAL_FILTER_UNSUPPORTED_VELOCITY;
  const int32_t q = (int32_t)((0x10U - (q_code & 7U)) << (4U - q_exponent));
  uint16_t k = (uint16_t)(word & 0x07ffU);
  if (k != 0U) k = (uint16_t)(k | 0x0800U);

  state->q = q;
  state->b = 0;
  state->low = 0;
  state->k = k;
  return MU10_EXPERIMENTAL_FILTER_OK;
}

mu10_experimental_filter_status mu10_experimental_filter_init(
    mu10_experimental_filter_state* const state, const uint8_t velocity) {
  if (state == NULL) return MU10_EXPERIMENTAL_FILTER_INVALID_ARGUMENT;
  if (velocity == 0U || velocity > 127U)
    return MU10_EXPERIMENTAL_FILTER_UNSUPPORTED_VELOCITY;
  return initialize_qk(state, qk_by_velocity[(size_t)velocity - 1U]);
}

mu10_experimental_filter_status mu10_experimental_filter_init_oboe(
    mu10_experimental_filter_state* const state, const uint8_t velocity,
    const int16_t key_qk_offset) {
  if (state == NULL) return MU10_EXPERIMENTAL_FILTER_INVALID_ARGUMENT;
  if (velocity == 0U || velocity > 127U)
    return MU10_EXPERIMENTAL_FILTER_UNSUPPORTED_VELOCITY;
  const int32_t word =
      (int32_t)oboe_qk_by_velocity[(size_t)velocity - 1U] + key_qk_offset;
  if (word < 0 || word > UINT16_MAX)
    return MU10_EXPERIMENTAL_FILTER_UNSUPPORTED_VELOCITY;
  return initialize_qk(state, (uint16_t)word);
}

int32_t mu10_experimental_filter_step(mu10_experimental_filter_state* const state,
                                      const int16_t input) {
  if (state == NULL) return 0;
  const uint32_t km = state->k;
  const int64_t coefficient =
      (int64_t)(0x101U + (km & 0xffU)) << (km >> 8U);
  const int64_t feedback = arithmetic_shift_right((int64_t)state->q * state->b, 7U);
  const int64_t high = ((int64_t)input * 64) - state->low - feedback;
  state->b = clamp_int32((int64_t)state->b +
                         arithmetic_shift_right(coefficient * high, 24U));
  state->low = clamp_int32((int64_t)state->low +
                           arithmetic_shift_right(coefficient * state->b, 24U));
  return state->low;
}
