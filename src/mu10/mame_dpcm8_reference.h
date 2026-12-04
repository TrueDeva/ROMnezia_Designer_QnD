#ifndef QND_MU10_MAME_DPCM8_REFERENCE_H
#define QND_MU10_MAME_DPCM8_REFERENCE_H

#include <stddef.h>
#include <stdint.h>

typedef struct qnd_mu10_mame_dpcm8_first_fetch_result {
    uint32_t fetch_address;
    uint8_t wave_byte;
} qnd_mu10_mame_dpcm8_first_fetch_result;

/* Bounded MAME SWP00 compressed-sample state projection. This is a research
   reference, not an established MU-10 silicon law and never an audio fallback.
   The arithmetic follows the locally retained MAME SWP00 reference source
   (BSD-3-Clause; source SHA-256
   b7427e27e35179f09a0391a24852dbb2cd7f1f83d724b9ee8a267bd98404ce6d).
   Exact use requires a state produced by reset and subsequent steps with a
   fixed format. step validates mode and scale, but does not prove that an
   arbitrary caller-supplied predictor state is reachable from reset; such
   states are outside the qualified projection domain. */
typedef struct qnd_mu10_mame_dpcm8_state {
    int16_t sample0;
    int16_t sample1;
    int32_t delta;
    uint8_t mode;
    uint8_t scale;
} qnd_mu10_mame_dpcm8_state;

enum {
    QND_MU10_MAME_DPCM8_STEP_OK = 0,
    QND_MU10_MAME_DPCM8_STEP_NULL = 1,
    QND_MU10_MAME_DPCM8_STEP_FORMAT = 2,
    QND_MU10_MAME_DPCM8_STEP_OVERLAP = 3
};

static inline int qnd_mu10_mame_dpcm8_reset(
    const uint8_t mame_format,
    qnd_mu10_mame_dpcm8_state *state) {
    qnd_mu10_mame_dpcm8_state next;
    if (state == NULL) {
        return QND_MU10_MAME_DPCM8_STEP_NULL;
    }
    if ((mame_format & 0xc0U) != 0xc0U) {
        return QND_MU10_MAME_DPCM8_STEP_FORMAT;
    }
    next.sample0 = 0;
    next.sample1 = 0;
    next.delta = 0;
    next.mode = (uint8_t)(mame_format & 3U);
    next.scale = (uint8_t)((mame_format >> 2U) & 7U);
    *state = next;
    return QND_MU10_MAME_DPCM8_STEP_OK;
}

static inline int qnd_mu10_mame_dpcm8_step(
    const qnd_mu10_mame_dpcm8_state *state,
    const uint8_t input,
    qnd_mu10_mame_dpcm8_state *result) {
    static const int16_t offsets[4] = {0, 0x20, 0x60, 0xe0};
    static const int32_t max_value[8] = {
        0x7fff, 0x7ffe, 0x7ffc, 0x7ff8, 0x7ff0, 0x7fe0, 0x7fc0, 0x7f80
    };
    qnd_mu10_mame_dpcm8_state next;
    const uintptr_t state_address = (uintptr_t)state;
    const uintptr_t result_address = (uintptr_t)result;
    uint32_t magnitude;
    uint32_t exponent;
    int32_t expanded;
    int64_t delta;
    int64_t sample;

    if (state == NULL || result == NULL) {
        return QND_MU10_MAME_DPCM8_STEP_NULL;
    }
    if ((state_address <= result_address &&
         (result_address - state_address) < sizeof(*state)) ||
        (result_address < state_address &&
         (state_address - result_address) < sizeof(*result))) {
        return QND_MU10_MAME_DPCM8_STEP_OVERLAP;
    }
    if (state->mode > 3U || state->scale > 7U) {
        return QND_MU10_MAME_DPCM8_STEP_FORMAT;
    }

    magnitude = (uint32_t)(input & 0x7fU);
    exponent = magnitude >> 5U;
    expanded = (int32_t)((magnitude & 0x1fU) << exponent) + offsets[exponent];
    if (input == 0x80U) {
        expanded = 0x88;
    } else if ((input & 0x80U) != 0U) {
        expanded = -expanded;
    }

    next = *state;
    next.sample0 = state->sample1;
    delta = (int64_t)state->delta + expanded;
    sample = (int64_t)state->sample1 + (delta * (INT64_C(1) << state->scale));
    if (sample < -32768) {
        sample = -32768;
        delta = 0;
    } else if (sample > max_value[state->scale]) {
        sample = max_value[state->scale];
        delta = 0;
    }
    next.sample1 = (int16_t)sample;

    switch (state->mode) {
    case 0U: delta = (delta * 7) / 8; break;
    case 1U: delta = (delta * 3) / 4; break;
    case 2U: delta /= 2; break;
    default: delta = 0; break;
    }
    next.delta = (int32_t)delta;
    *result = next;
    return QND_MU10_MAME_DPCM8_STEP_OK;
}

enum {
    QND_MU10_MAME_DPCM8_FIRST_FETCH_OK = 0,
    QND_MU10_MAME_DPCM8_FIRST_FETCH_NULL = 1,
    QND_MU10_MAME_DPCM8_FIRST_FETCH_OUT_OF_RANGE = 2,
    QND_MU10_MAME_DPCM8_FIRST_FETCH_OVERLAP = 3
};

/* Bounded MAME SWP00 DPCM-8 reference projection for the first key-on fetch.
   MAME starts m_pos at -m_start, sets m_dpcm_pos to m_pos+1, then read_8c
   fetches m_address+m_dpcm_pos. This models that software reference only;
   it is not a native SWP00 law and must not be used as an audio fallback. */
static inline int qnd_mu10_mame_dpcm8_first_fetch(
    const uint8_t *wave_rom,
    const size_t wave_rom_bytes,
    const uint32_t mame_address,
    const uint16_t mame_start,
    qnd_mu10_mame_dpcm8_first_fetch_result *result) {
    qnd_mu10_mame_dpcm8_first_fetch_result next;
    uint32_t mame_pos;
    uint32_t mame_dpcm_pos;
    uint32_t fetch_address;
    const uintptr_t result_address = (uintptr_t)result;
    const uintptr_t wave_address = (uintptr_t)wave_rom;

    if (wave_rom == NULL || result == NULL) {
        return QND_MU10_MAME_DPCM8_FIRST_FETCH_NULL;
    }
    if (wave_rom_bytes != 0U &&
        ((result_address <= wave_address &&
          (wave_address - result_address) < sizeof(*result)) ||
         (wave_address < result_address &&
          (result_address - wave_address) < wave_rom_bytes))) {
        return QND_MU10_MAME_DPCM8_FIRST_FETCH_OVERLAP;
    }

    /* Match MAME's s32 m_pos -> u32 m_dpcm_pos conversion and addition. */
    mame_pos = 0U - (uint32_t)mame_start;
    mame_dpcm_pos = mame_pos + 1U;
    fetch_address = mame_address + mame_dpcm_pos;
    if ((uint64_t)fetch_address >= (uint64_t)wave_rom_bytes) {
        return QND_MU10_MAME_DPCM8_FIRST_FETCH_OUT_OF_RANGE;
    }

    next.fetch_address = fetch_address;
    next.wave_byte = wave_rom[fetch_address];
    *result = next;
    return QND_MU10_MAME_DPCM8_FIRST_FETCH_OK;
}

#endif
