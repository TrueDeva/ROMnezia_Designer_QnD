#ifndef GEHENNA_ADEL_SCVA_FLANGER_BALANCE_H
#define GEHENNA_ADEL_SCVA_FLANGER_BALANCE_H

/*
 * Evidence-backed SCVA Stereo Flanger balance programmer (raw slot 16,
 * 01 23).  The legal domain is 1..127.  Cells 0x66/0xA9 carry the primary
 * lane and cells 0x67/0xAA carry the secondary lane.  Each lane is a
 * quantized 1/128 gain surface with a reset epsilon; this helper captures
 * that programmer law only.  The Flanger history, interpolation, feedback,
 * and stereo output laws remain unresolved.
 */

#include <stdint.h>

#define GEHENNA_SCVA_FLANGER_BALANCE_RAW_MIN 1u
#define GEHENNA_SCVA_FLANGER_BALANCE_RAW_MAX 127u
#define GEHENNA_SCVA_FLANGER_BALANCE_EPSILON 1.0e-5f
#define GEHENNA_SCVA_FLANGER_BALANCE_DENOMINATOR 128.0f

static inline uint8_t gehenna_scva_flanger_balance_clamp_raw(
    uint8_t raw_balance)
{
    if (raw_balance < GEHENNA_SCVA_FLANGER_BALANCE_RAW_MIN)
        return GEHENNA_SCVA_FLANGER_BALANCE_RAW_MIN;
    if (raw_balance > GEHENNA_SCVA_FLANGER_BALANCE_RAW_MAX)
        return GEHENNA_SCVA_FLANGER_BALANCE_RAW_MAX;
    return raw_balance;
}

/* Return the observed numerator for cells 0x66 and 0xA9. */
static inline uint8_t gehenna_scva_flanger_balance_primary_numerator(
    uint8_t raw_balance)
{
    const uint32_t raw =
        (uint32_t)gehenna_scva_flanger_balance_clamp_raw(raw_balance);
    if (raw <= 64u)
        return 127u;
    if (raw >= 114u)
        return 0u;
    return (uint8_t)((127u * (114u - raw)) / 50u);
}

/* Return the observed numerator for cells 0x67 and 0xAA. */
static inline uint8_t gehenna_scva_flanger_balance_secondary_numerator(
    uint8_t raw_balance)
{
    const uint32_t raw =
        (uint32_t)gehenna_scva_flanger_balance_clamp_raw(raw_balance);
    if (raw <= 14u)
        return 0u;
    if (raw >= 64u)
        return 127u;
    return (uint8_t)((127u * (raw - 14u)) / 50u);
}

static inline float gehenna_scva_flanger_balance_primary_coefficient(
    uint8_t raw_balance)
{
    const uint8_t numerator =
        gehenna_scva_flanger_balance_primary_numerator(raw_balance);
    return numerator == 0u
               ? GEHENNA_SCVA_FLANGER_BALANCE_EPSILON
               : (float)numerator / GEHENNA_SCVA_FLANGER_BALANCE_DENOMINATOR;
}

static inline float gehenna_scva_flanger_balance_secondary_coefficient(
    uint8_t raw_balance)
{
    const uint8_t numerator =
        gehenna_scva_flanger_balance_secondary_numerator(raw_balance);
    return numerator == 0u
               ? GEHENNA_SCVA_FLANGER_BALANCE_EPSILON
               : (float)numerator / GEHENNA_SCVA_FLANGER_BALANCE_DENOMINATOR;
}

/*
 * The oracle exposes one additional interaction at the exact centre
 * balance.  When the feedback lane is negative and a history-driving control
 * leaves its factory value, the secondary lane follows the feedback-derived
 * balance table instead of the centre-balance plateau.  This is intentionally
 * kept as a narrow cross-control seam; it is not a claim that the complete
 * Flanger controller or stereo law has been recovered.
 */
static inline float gehenna_scva_flanger_balance_secondary_effective_coefficient(
    uint8_t raw_balance, uint8_t raw_feedback, uint8_t raw_predelay,
    uint8_t raw_depth, uint8_t raw_phase)
{
    if (raw_balance == 64u && raw_feedback < 64u &&
        (raw_predelay != 16u || raw_depth != 24u || raw_phase != 90u))
        return gehenna_scva_flanger_balance_secondary_coefficient(raw_feedback);
    return gehenna_scva_flanger_balance_secondary_coefficient(raw_balance);
}

#endif
