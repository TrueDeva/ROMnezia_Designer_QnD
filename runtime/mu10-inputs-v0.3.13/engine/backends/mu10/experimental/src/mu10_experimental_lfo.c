#include "mu10_experimental_lfo.h"

#include <stddef.h>

#define MU10_LFO_COUNTER_MASK UINT32_C(0x3fffff)
#define MU10_LFO_CENTER       INT64_C(0x200000)
#define MU10_LFO_DENOMINATOR  INT64_C(0x200000)

static uint32_t lfo_increment(const uint8_t speed) {
  const uint32_t exponent = ((uint32_t)speed >> 3U) & 7U;
  const uint32_t mantissa = (uint32_t)speed & 7U;
  if (exponent < 7U)
    return (8U | mantissa) << exponent;
  return (8U + 2U * mantissa) << 7U;
}

static int32_t arithmetic_shift_21(const int64_t value) {
  if (value >= 0)
    return (int32_t)(value / MU10_LFO_DENOMINATOR);
  return (int32_t)(-((-value + MU10_LFO_DENOMINATOR - 1) /
                     MU10_LFO_DENOMINATOR));
}

void mu10_experimental_lfo_reset(mu10_experimental_lfo_state *state) {
  if (state == NULL) return;
  state->counter = 0U;
  state->speed = 0x80U;
  state->pitch_depth = 0U;
  state->latest_pitch_modulation = 0;
}

void mu10_experimental_lfo_configure(mu10_experimental_lfo_state *state,
                                     const uint8_t speed,
                                     const uint8_t pitch_depth) {
  if (state == NULL) return;
  state->speed = speed;
  state->pitch_depth = pitch_depth;
}

void mu10_experimental_lfo_set_pitch_depth(mu10_experimental_lfo_state *state,
                                           const uint8_t pitch_depth) {
  if (state == NULL) return;
  state->pitch_depth = pitch_depth;
}

int32_t mu10_experimental_lfo_step(mu10_experimental_lfo_state *state) {
  uint32_t shaped;
  int64_t centered;
  if (state == NULL) return 0;

  state->counter = (state->counter + lfo_increment(state->speed)) &
                   MU10_LFO_COUNTER_MASK;
  if ((state->speed & 0x80U) != 0U) {
    state->latest_pitch_modulation = 0;
    return 0;
  }

  if ((state->speed & 0x40U) != 0U) {
    shaped = ((state->counter << 1U) & MU10_LFO_COUNTER_MASK) ^
             ((state->counter & UINT32_C(0x200000)) != 0U
                  ? MU10_LFO_COUNTER_MASK : 0U);
  } else {
    shaped = state->counter;
  }
  centered = (int64_t)shaped - MU10_LFO_CENTER;
  state->latest_pitch_modulation = arithmetic_shift_21(
      centered * (int64_t)state->pitch_depth);
  return state->latest_pitch_modulation;
}

uint8_t mu10_experimental_oboe_pitch_depth(const uint8_t controller) {
  static const uint8_t depth_by_level[10] = {
      0x02U, 0x06U, 0x0cU, 0x12U, 0x18U,
      0x1eU, 0x24U, 0x2aU, 0x32U, 0x3aU};
  uint32_t level = ((uint32_t)controller * 10U) / 128U;
  if (level > 9U) level = 9U;
  return depth_by_level[level];
}
