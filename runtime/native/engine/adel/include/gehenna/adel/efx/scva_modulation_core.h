#ifndef GEHENNA_ADEL_SCVA_MODULATION_CORE_H
#define GEHENNA_ADEL_SCVA_MODULATION_CORE_H

/*
 * C-compatible SCVA Tremolo/Auto Pan recurrence.
 *
 * The public ADEL facades own their parameter validation, scheduling,
 * coefficient programming, and snapshot envelopes.  This header owns only
 * the decompilation-backed sample recurrence so those facades cannot drift
 * in state topology or arithmetic.  It intentionally has no allocation or
 * ABI assumptions and is safe to include from C11 and C++ translation units.
 */

#include <math.h>
#include <stdint.h>

typedef struct gehenna_scva_modulation_core_sample {
    float left;
    float right;
} gehenna_scva_modulation_core_sample;

static inline gehenna_scva_modulation_core_sample
gehenna_scva_modulation_core_process_with_level(
    float *state, uint32_t *cursor, const float *coefficients,
    uint8_t auto_pan, float level_override, float input_left,
    float input_right)
{
    const float *c = coefficients;
    float f4, f6, f7, f9;
    float phase, envelope, controller;
    float left_lane, right_lane, left, right;
    const float level_left = level_override >= 0.0f ? level_override : c[0x000u];
    const float level_right = level_override >= 0.0f ? level_override : c[0x170u];
    const float mode_right_lane = auto_pan ? -0.5f : c[0x046u];
    uint32_t i;
    gehenna_scva_modulation_core_sample output;
#define MOD_STATE(offset) \
    state[((*cursor) + ((uint32_t)(offset) >> 2u)) & 0xffu]

    *cursor = (*cursor - 1u) & 0xffu;
    MOD_STATE(0x1f8u) = input_right + input_right;
    f4 = level_right * MOD_STATE(0x1e0u) + 1.0e-8f;
    f6 = c[0x001u] * MOD_STATE(0x1f8u) + 1.0e-8f;
    MOD_STATE(0x1d4u) = f4;
    f4 = f4 * c[0x003u] + 1.0e-8f;
    MOD_STATE(0x1d4u) = f4;
    right = c[0x006u] * f4 + 1.0e-8f;
    MOD_STATE(0x1f8u) = f6 * c[0x004u] + 1.0e-8f;
    f6 = c[0x00bu] * MOD_STATE(0x1f8u) + 1.0e-8f;
    f4 = c[0x00au] * MOD_STATE(0x1fcu) + 1.0e-8f;
    MOD_STATE(0x1d4u) = f4;
    MOD_STATE(0x1d4u) = f6;
    f7 = (c[0x00eu] + 1.0e-5f) * f4 +
         c[0x00cu] * MOD_STATE(0x18u) + 1.0e-8f;
    f9 = (c[0x010u] + 1.0e-5f) * f6 +
         MOD_STATE(0x20u) * c[0x011u] + 1.0e-8f;
    MOD_STATE(0x1fcu) = f7;
    MOD_STATE(0x1f8u) = f9;
    f4 = (c[0x013u] + 1.0e-5f) * f7 +
         MOD_STATE(0x18u) * c[0x014u] + 1.0e-8f;
    MOD_STATE(0x14u) = f4;
    f6 = (c[0x016u] + 1.0e-5f) * f9 +
         MOD_STATE(0x20u) * c[0x017u] + 1.0e-8f;
    MOD_STATE(0x1cu) = f6;

    {
        const float raw_phase = c[0x01cu] * MOD_STATE(0x28u) +
            1.48828e-8f + c[0x01eu] * 0.00048828f;
        const float turns = floorf((raw_phase + 1.0f) * 0.5f);
        phase = raw_phase - turns * 2.0f;
        if (phase >= 1.0f) phase -= 2.0f;
        if (phase < -1.0f) phase += 2.0f;
    }
    MOD_STATE(0x24u) = phase;
    envelope = fabsf(phase * c[0x022u]);
    controller = phase * c[0x021u] + c[0x020u] * 0.5f + 1.0e-8f;
    {
        const float turns = floorf((controller + 1.0f) * 0.5f);
        controller -= turns * 2.0f;
        if (controller >= 1.0f) controller -= 2.0f;
        if (controller < -1.0f) controller += 2.0f;
    }
    MOD_STATE(0x44u) = envelope + 1.0e-8f;
    f4 = (controller + 1.0e-5f) * MOD_STATE(0x44u) + 1.0e-8f;
    MOD_STATE(0x1d4u) = f4;
    f4 = c[0x029u] * f4;
    f9 = MOD_STATE(0x44u) * c[0x027u] + c[0x028u] * 0.5f + 1.0e-8f;
    MOD_STATE(0x44u) = f9;
    MOD_STATE(0x40u) = f4 + 1.0e-8f;
    MOD_STATE(0x44u) = c[0x02bu] * f9 + 1.0e-8f;
    if (f4 >= 0.0f) f4 = c[0x034u] * 0.5f;
    MOD_STATE(0x48u) = f4 + 1.0e-8f;
    f4 = MOD_STATE(0x24u) * c[0x036u] + 1.0e-8f;
    f9 = c[0x037u] * MOD_STATE(0x48u) +
         c[0x038u] * MOD_STATE(0x24u) +
         c[0x039u] * f4 + c[0x03au] * MOD_STATE(0x44u) +
         c[0x03bu] * MOD_STATE(0x40u) + 1.0e-8f;
    MOD_STATE(0x1d4u) = f9;
    f9 = (c[0x041u] + 1.0e-5f) * MOD_STATE(0x50u) +
         (c[0x03fu] + 1.0e-5f) * f9 + 1.0e-8f;
    MOD_STATE(0x2cu) = f9;
    MOD_STATE(0x4cu) = f9;
    MOD_STATE(0x30u) = f9;
    f7 = c[0x045u] * MOD_STATE(0x2cu) + c[0x047u] * 0.5f + 1.0e-8f;
    f6 = mode_right_lane * MOD_STATE(0x30u) +
         c[0x048u] * 0.5f + 1.0e-8f;
    MOD_STATE(0x1d4u) = f7;
    MOD_STATE(0x1d4u) = f6;
    left_lane = f7 * c[0x04au] + c[0x049u] * 0.5f + 1.0e-8f;
    right_lane = f6 * c[0x04cu] + c[0x04bu] * 0.5f + 1.0e-8f;

    f6 = right_lane + 1.0e-5f;
    f9 = (left_lane + 1.0e-5f) * MOD_STATE(0x1fcu) + 1.0e-8f;
    MOD_STATE(0x1d4u) = f9;
    f7 = f6 * MOD_STATE(0x1f8u) + 1.0e-8f;
    MOD_STATE(0x1d4u) = f7;
    MOD_STATE(0x180u) = c[0x054u] * f9 + c[0x053u] * MOD_STATE(0x1fcu) + 1.0e-8f;
    MOD_STATE(0x190u) = c[0x056u] * f7 + MOD_STATE(0x1f8u) * c[0x055u] + 1.0e-8f;
    f9 = (c[0x05du] + 1.0e-5f) * MOD_STATE(0x184u) +
         (c[0x05bu] + 1.0e-5f) * MOD_STATE(0x180u) +
         (c[0x05fu] + 1.0e-5f) * MOD_STATE(0x188u) + 1.0e-8f;
    MOD_STATE(0x184u) = f9;
    f9 = (c[0x063u] + 1.0e-5f) * f9 +
         (c[0x061u] + 1.0e-5f) * MOD_STATE(0x188u) +
         (c[0x065u] + 1.0e-5f) * MOD_STATE(0x18cu) + 1.0e-8f;
    MOD_STATE(0x188u) = f9;
    MOD_STATE(0x1e4u) = f9;
    f9 = (c[0x06du] + 1.0e-5f) * MOD_STATE(0x194u) +
         (c[0x06bu] + 1.0e-5f) * MOD_STATE(0x190u) +
         (c[0x06fu] + 1.0e-5f) * MOD_STATE(0x198u) + 1.0e-8f;
    MOD_STATE(0x194u) = f9;
    f9 = (c[0x073u] + 1.0e-5f) * f9 +
         (c[0x071u] + 1.0e-5f) * MOD_STATE(0x198u) +
         (c[0x075u] + 1.0e-5f) * MOD_STATE(0x19cu) + 1.0e-8f;
    MOD_STATE(0x198u) = f9;
    MOD_STATE(0x1dcu) = f9;

    MOD_STATE(0x1f8u) = input_left + input_left;
    f6 = level_left * MOD_STATE(0x1e4u) + 1.0e-8f;
    f4 = c[0x171u] * MOD_STATE(0x1f8u) + 1.0e-8f;
    f6 = c[0x173u] * f6 + 1.0e-8f;
    left = c[0x176u] * f6 + 1.0e-8f;
    MOD_STATE(0x1f8u) = c[0x174u] * f4 + 1.0e-8f;

    for (i = 0u; i < 256u; ++i) {
        if (!isfinite(state[i]) || fabsf(state[i]) > 1.0e6f) {
            for (i = 0u; i < 256u; ++i) state[i] = 1.0e-5f;
            break;
        }
    }
    output.left = left * 0.5f;
    output.right = right * 0.5f;
    if (fabsf(output.left) < 1.0e-7f)
        output.left = copysignf(1.0e-7f, output.left);
#undef MOD_STATE
    return output;
}

/* Static-coefficient entry used by the standalone C++ processor and by
 * callers that do not have a live controller override. */
static inline gehenna_scva_modulation_core_sample
gehenna_scva_modulation_core_process(
    float *state, uint32_t *cursor, const float *coefficients,
    uint8_t auto_pan, float input_left, float input_right)
{
    return gehenna_scva_modulation_core_process_with_level(
        state, cursor, coefficients, auto_pan, -1.0f, input_left,
        input_right);
}

#endif
