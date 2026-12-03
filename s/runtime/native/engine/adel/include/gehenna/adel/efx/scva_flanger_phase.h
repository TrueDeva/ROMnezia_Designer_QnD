#ifndef GEHENNA_ADEL_SCVA_FLANGER_PHASE_H
#define GEHENNA_ADEL_SCVA_FLANGER_PHASE_H

/*
 * Recovered programmer boundary for the SCVA Stereo Flanger Phase control.
 * This is deliberately only a coefficient helper: it does not claim the
 * effect's history, feedback, interpolation, or stereo output law.
 *
 * A complete legal-domain sweep of the pinned SCCore oracle showed a linear
 * fixed-point ramp for raw phases 1..89 (raw * 91 / 4096), a reset epsilon at
 * zero, and an endpoint clamp at raw 90. Keeping this conversion in a small
 * C-compatible helper prevents C11/C++ implementations from drifting when a
 * dedicated Flanger state model is eventually admitted.
 */

#include <stdint.h>

#define GEHENNA_SCVA_FLANGER_PHASE_RAW_MAX 90u
#define GEHENNA_SCVA_FLANGER_PHASE_COEFFICIENT_EPSILON 1.0e-5f
#define GEHENNA_SCVA_FLANGER_PHASE_COEFFICIENT_NUMERATOR 91u
#define GEHENNA_SCVA_FLANGER_PHASE_COEFFICIENT_DENOMINATOR 4096.0f
#define GEHENNA_SCVA_FLANGER_PHASE_COEFFICIENT_ENDPOINT 2.0f

static inline float gehenna_scva_flanger_phase_coefficient(uint8_t raw_phase)
{
    if (raw_phase == 0u)
        return GEHENNA_SCVA_FLANGER_PHASE_COEFFICIENT_EPSILON;
    if (raw_phase >= GEHENNA_SCVA_FLANGER_PHASE_RAW_MAX)
        return GEHENNA_SCVA_FLANGER_PHASE_COEFFICIENT_ENDPOINT;
    return ((float)raw_phase *
            (float)GEHENNA_SCVA_FLANGER_PHASE_COEFFICIENT_NUMERATOR) /
           GEHENNA_SCVA_FLANGER_PHASE_COEFFICIENT_DENOMINATOR;
}

#endif
