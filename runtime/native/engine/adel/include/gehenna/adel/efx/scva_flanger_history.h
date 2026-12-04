#ifndef GEHENNA_ADEL_SCVA_FLANGER_HISTORY_H
#define GEHENNA_ADEL_SCVA_FLANGER_HISTORY_H

/*
 * Evidence-backed address and interpolation boundary for the SCVA Stereo
 * Flanger history read. This is deliberately only a primitive: it does not
 * claim the effect's feedback, filter, or stereo topology has been recovered.
 *
 * The private x86-64 analysis records a non-negative phase converted through
 * a 2^27 fixed-point accumulator, with ten fractional address bits. The
 * resulting address is read from a long ring and linearly interpolated. The
 * physical ring/window geometry is captured as constants below, while the
 * caller still supplies the live cursor and history storage.
 */

#include <stdint.h>

#define GEHENNA_SCVA_FLANGER_HISTORY_RING_LENGTH 262144u
#define GEHENNA_SCVA_FLANGER_HISTORY_WINDOW_LENGTH 65536u
#define GEHENNA_SCVA_FLANGER_PHASE_ADDRESS_SPAN 8192u
#define GEHENNA_SCVA_FLANGER_PHASE_FIXED_SCALE 134217728.0f
#define GEHENNA_SCVA_FLANGER_INTERPOLATION_BITS 10u
#define GEHENNA_SCVA_FLANGER_INTERPOLATION_STEPS 1024u
#define GEHENNA_SCVA_FLANGER_INTERPOLATION_MASK 0x3ffu

typedef struct gehenna_scva_flanger_history_position {
    uint32_t index;
    float fraction;
} gehenna_scva_flanger_history_position;

static inline float gehenna_scva_flanger_wrap_phase(float phase)
{
    while (phase >= 1.0f) phase -= 2.0f;
    while (phase < -1.0f) phase += 2.0f;
    return phase;
}

/* Convert the non-negative history phase to the recovered fixed-point
 * address. Values outside [0, 1] are clamped before conversion; 1.0 wraps to
 * the ring origin. */
static inline gehenna_scva_flanger_history_position
gehenna_scva_flanger_history_position_for_phase(float normalized_phase,
                                                 uint32_t ring_length)
{
    gehenna_scva_flanger_history_position result;
    uint32_t fixed;
    uint32_t address;

    result.index = 0u;
    result.fraction = 0.0f;
    if (ring_length == 0u) return result;
    if (!(normalized_phase > 0.0f)) normalized_phase = 0.0f;
    if (normalized_phase > 1.0f) normalized_phase = 1.0f;

    fixed = (uint32_t)(normalized_phase *
                       GEHENNA_SCVA_FLANGER_PHASE_FIXED_SCALE);
    address = fixed >> 4u;
    result.index = (address >> GEHENNA_SCVA_FLANGER_INTERPOLATION_BITS) %
                   ring_length;
    result.fraction = (float)(address & GEHENNA_SCVA_FLANGER_INTERPOLATION_MASK) /
                      (float)GEHENNA_SCVA_FLANGER_INTERPOLATION_STEPS;
    return result;
}

/* Apply the recovered blend expression to two adjacent history samples. */
static inline float gehenna_scva_flanger_history_interpolate(
    const float *history, uint32_t history_length,
    gehenna_scva_flanger_history_position position, float base_gain,
    float epsilon)
{
    uint32_t next;
    float first;
    float second;

    if (history == 0 || history_length == 0u) return epsilon;
    next = position.index + 1u;
    if (next >= history_length) next = 0u;
    first = history[position.index % history_length];
    second = history[next];
    return (first * base_gain + position.fraction * second) -
           first * position.fraction + epsilon;
}

/* Translate a phase-relative address into the physical ring while preserving
 * the processor's moving cursor. */
static inline uint32_t gehenna_scva_flanger_history_ring_index(
    uint32_t cursor, gehenna_scva_flanger_history_position position,
    uint32_t ring_length)
{
    if (ring_length == 0u) return 0u;
    return (cursor + position.index) % ring_length;
}

static inline float gehenna_scva_flanger_history_interpolate_at_cursor(
    const float *history, uint32_t ring_length, uint32_t cursor,
    gehenna_scva_flanger_history_position position, float base_gain,
    float epsilon)
{
    uint32_t first_index;
    uint32_t next_index;
    float first;
    float second;

    if (history == 0 || ring_length == 0u) return epsilon;
    first_index = gehenna_scva_flanger_history_ring_index(
        cursor, position, ring_length);
    next_index = first_index + 1u;
    if (next_index >= ring_length) next_index = 0u;
    first = history[first_index];
    second = history[next_index];
    return (first * base_gain + position.fraction * second) -
           first * position.fraction + epsilon;
}

/* The oracle's wrap helper advances the history cursor before each sample:
 * the cursor walks backwards through the ring and restarts at
 * (ring_length - window_length). */
static inline uint32_t gehenna_scva_flanger_history_cursor_before_sample(
    uint32_t cursor, uint32_t ring_length, uint32_t window_length)
{
    uint32_t window_origin;

    if (ring_length == 0u || window_length == 0u ||
        window_length > ring_length)
        return 0u;
    window_origin = ring_length - window_length;
    if (cursor == 0u || cursor > window_origin) return window_origin;
    return cursor - 1u;
}

static inline void gehenna_scva_flanger_history_write_current(
    float *history, uint32_t ring_length, uint32_t cursor, float sample)
{
    if (history == 0 || ring_length == 0u) return;
    history[cursor % ring_length] = sample;
}

#endif
