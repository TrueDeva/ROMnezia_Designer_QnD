#include "mu10_experimental_envelope.h"

#include <limits.h>
#include <stddef.h>

static const uint8_t oboe_glo_by_velocity[127] = {
  0xD6U, 0xC2U, 0xB6U, 0xAAU, 0xA2U, 0x9AU, 0x96U, 0x8EU,
  0x8AU, 0x86U, 0x82U, 0x7EU, 0x7AU, 0x78U, 0x76U, 0x72U,
  0x70U, 0x6EU, 0x6AU, 0x68U, 0x66U, 0x64U, 0x62U, 0x60U,
  0x5EU, 0x5EU, 0x5CU, 0x5AU, 0x58U, 0x56U, 0x56U, 0x54U,
  0x52U, 0x52U, 0x50U, 0x4EU, 0x4EU, 0x4CU, 0x4AU, 0x4AU,
  0x48U, 0x48U, 0x46U, 0x46U, 0x44U, 0x44U, 0x42U, 0x42U,
  0x40U, 0x40U, 0x3EU, 0x3EU, 0x3CU, 0x3CU, 0x3AU, 0x3AU,
  0x3AU, 0x38U, 0x38U, 0x38U, 0x36U, 0x36U, 0x36U, 0x34U,
  0x34U, 0x32U, 0x32U, 0x32U, 0x30U, 0x30U, 0x30U, 0x2EU,
  0x2EU, 0x2EU, 0x2EU, 0x2CU, 0x2CU, 0x2CU, 0x2AU, 0x2AU,
  0x2AU, 0x2AU, 0x28U, 0x28U, 0x28U, 0x26U, 0x26U, 0x26U,
  0x26U, 0x24U, 0x24U, 0x24U, 0x24U, 0x22U, 0x22U, 0x22U,
  0x22U, 0x20U, 0x20U, 0x20U, 0x20U, 0x1EU, 0x1EU, 0x1EU,
  0x1EU, 0x1EU, 0x1CU, 0x1CU, 0x1CU, 0x1CU, 0x1CU, 0x1AU,
  0x1AU, 0x1AU, 0x1AU, 0x1AU, 0x18U, 0x18U, 0x18U, 0x18U,
  0x18U, 0x16U, 0x16U, 0x16U, 0x16U, 0x16U, 0x16U
};

static uint16_t interpolation_step(const uint32_t speed,
                                  const uint32_t sample_counter) {
  static const uint8_t fast_mask[8] = {
    0x00U, 0x80U, 0x88U, 0xA8U, 0xAAU, 0xEAU, 0xEEU, 0xFEU
  };
  static const uint16_t slow_mask[8] = {
    0xAAAAU, 0xEAAAU, 0xEAEAU, 0xEEEAU,
    0xEEEEU, 0xFEEEU, 0xFEFEU, 0xFFFEU
  };
  uint32_t k0;
  uint32_t k1;

  if (speed >= 0x78U) return 0x1FU;
  k0 = speed >> 3U;
  k1 = speed & 7U;
  if (speed >= 0x58U) {
    uint32_t a;
    uint32_t b;
    k0 -= 10U;
    a = (2U << k0) - 1U;
    b = (1U << k0) - 1U;
    return ((uint32_t)fast_mask[k1] << (sample_counter & 7U)) & 0x80U
               ? (uint16_t)a : (uint16_t)b;
  }

  k0 = 10U - k0;
  if ((sample_counter & ((1U << k0) - 1U)) != 0U) return 0U;
  return ((uint32_t)slow_mask[k1] << ((sample_counter >> k0) & 0x0FU)) &
                 0x8000U
             ? 1U : 0U;
}

static int32_t clamp_level(const int32_t level) {
  if (level < 0) return 0;
  if (level > 0x0FFF) return 0x0FFF;
  return level;
}

mu10_experimental_envelope_status mu10_experimental_oboe_glo(
    const uint8_t velocity, const int8_t key_offset, uint8_t* const glo_register) {
  int32_t value;
  if (glo_register == NULL) return MU10_EXPERIMENTAL_ENVELOPE_INVALID_ARGUMENT;
  if (velocity == 0U || velocity > 127U)
    return MU10_EXPERIMENTAL_ENVELOPE_UNSUPPORTED_VELOCITY;
  value = (int32_t)oboe_glo_by_velocity[(size_t)velocity - 1U] + key_offset;
  if (value < 0 || value > UINT8_MAX)
    return MU10_EXPERIMENTAL_ENVELOPE_UNSUPPORTED_VELOCITY;
  *glo_register = (uint8_t)value;
  return MU10_EXPERIMENTAL_ENVELOPE_OK;
}

mu10_experimental_envelope_status mu10_experimental_envelope_init(
    mu10_experimental_envelope_state* const state, const uint8_t attack_speed,
    const uint8_t attack_level, const uint8_t decay_speed,
    const uint8_t decay_level) {
  if (state == NULL) return MU10_EXPERIMENTAL_ENVELOPE_INVALID_ARGUMENT;
  state->attack_speed = attack_speed;
  state->attack_level = attack_level;
  state->decay_speed = decay_speed;
  state->decay_level = decay_level;
  if ((decay_speed & 0x80U) != 0U) {
    state->level = 0U;
    state->mode = MU10_EXPERIMENTAL_ENVELOPE_DECAY;
  } else {
    state->level = (attack_speed & 0x80U) != 0U
                       ? (uint16_t)((uint16_t)attack_level << 4U) : 0U;
    state->mode = MU10_EXPERIMENTAL_ENVELOPE_ATTACK;
  }
  return MU10_EXPERIMENTAL_ENVELOPE_OK;
}

void mu10_experimental_envelope_note_off(
    mu10_experimental_envelope_state* const state, const uint8_t decay_speed,
    const uint8_t decay_level) {
  if (state == NULL) return;
  state->decay_speed = decay_speed;
  state->decay_level = decay_level;
  state->mode = MU10_EXPERIMENTAL_ENVELOPE_DECAY;
}

uint16_t mu10_experimental_envelope_step(
    mu10_experimental_envelope_state* const state,
    const uint32_t sample_counter) {
  int32_t level;
  uint16_t result;
  if (state == NULL) return 0x0FFFU;
  result = state->level;
  switch (state->mode) {
    case MU10_EXPERIMENTAL_ENVELOPE_ATTACK:
      if ((state->attack_speed & 0x80U) != 0U) {
        const uint32_t speed = (state->attack_speed & 0x7FU) +
                               (((uint32_t)state->level >> 7U) << 2U);
        level = (int32_t)state->level - interpolation_step(speed, sample_counter);
        if (level <= 0) {
          level = 0;
          state->mode = MU10_EXPERIMENTAL_ENVELOPE_DECAY;
        }
        state->level = (uint16_t)level;
      } else {
        level = (int32_t)state->level +
                interpolation_step(state->attack_speed, sample_counter);
        if (state->attack_level != 0U) {
          const int32_t limit = (int32_t)state->attack_level << 4U;
          if (level >= limit) {
            state->mode = MU10_EXPERIMENTAL_ENVELOPE_DECAY;
            if (level >= 0x0FFF) level = 0x0FFF;
          }
        } else if (level >= 0x0800) {
          level = 0;
          state->mode = MU10_EXPERIMENTAL_ENVELOPE_DECAY;
        }
        /* MAME's timed-attack branch emits zero attenuation for the entire
         * timed segment, even while its internal level counter advances.
         * Returning the old counter incorrectly fades Oboe during its
         * observed 0x7F/0x00 attack. */
        result = 0U;
        state->level = (uint16_t)clamp_level(level);
      }
      break;

    case MU10_EXPERIMENTAL_ENVELOPE_DECAY: {
      uint32_t speed = state->decay_speed & 0x7FU;
      const int32_t limit = (int32_t)state->decay_level << 4U;
      if (state->decay_speed >= 0xE0U) {
        speed = (uint32_t)state->decay_speed - 0x90U +
                (((uint32_t)state->level >> 7U) << 2U);
      }
      level = state->level;
      if (level < limit) {
        level += interpolation_step(speed, sample_counter);
        if (level > limit) {
          state->mode = MU10_EXPERIMENTAL_ENVELOPE_DONE;
          if (level > 0x0FFF) level = 0x0FFF;
        }
      } else if (level > limit) {
        level -= interpolation_step(speed, sample_counter);
        if (level < limit) {
          state->mode = MU10_EXPERIMENTAL_ENVELOPE_DONE;
          if (level < 0) level = 0;
        }
      } else {
        state->mode = MU10_EXPERIMENTAL_ENVELOPE_DONE;
      }
      state->level = (uint16_t)clamp_level(level);
      break;
    }

    case MU10_EXPERIMENTAL_ENVELOPE_DONE:
      break;
    default:
      state->level = 0x0FFFU;
      state->mode = MU10_EXPERIMENTAL_ENVELOPE_DONE;
      result = 0x0FFFU;
      break;
  }
  return result;
}

int mu10_experimental_envelope_active(
    const mu10_experimental_envelope_state* const state) {
  if (state == NULL) return 0;
  return state->mode != MU10_EXPERIMENTAL_ENVELOPE_DONE || state->level < 0x0800U;
}

static int64_t arithmetic_shift_right(const int64_t value, const unsigned bits) {
  if (bits == 0U) return value;
  if (value >= 0) return value >> bits;
  return -1 - ((-1 - value) >> bits);
}

int32_t mu10_experimental_volume_apply(const int32_t attenuation,
                                       const int32_t sample_16_6) {
  int64_t exponent;
  int64_t mantissa;
  int64_t multiplier;
  int64_t result;
  if (attenuation < 0 || attenuation >= 0x0FFF) return 0;
  exponent = attenuation >> 8;
  mantissa = attenuation & 0xFF;
  multiplier = (INT64_C(0x1000000) - (mantissa << 15U)) >> exponent;
  result = arithmetic_shift_right((int64_t)sample_16_6 * multiplier, 24U);
  if (result > INT32_MAX) return INT32_MAX;
  if (result < INT32_MIN) return INT32_MIN;
  return (int32_t)result;
}
