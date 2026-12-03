#ifndef GEHENNA_ADEL_SCVA_FLANGER_FEEDBACK_H
#define GEHENNA_ADEL_SCVA_FLANGER_FEEDBACK_H

/*
 * Evidence-backed SCVA Stereo Flanger feedback programmer (raw slot 6,
 * 01 23). The legal domain is 15..113. Cells 0x0A and 0x17 share the same
 * signed fixed-point map, with a distinct epsilon at the zero crossing.
 * This helper captures the programmer law only; feedback polarity and the
 * stateful recurrence remain unresolved.
 */

#include <stdint.h>

#define GEHENNA_SCVA_FLANGER_FEEDBACK_RAW_MIN 15u
#define GEHENNA_SCVA_FLANGER_FEEDBACK_RAW_MAX 113u
#define GEHENNA_SCVA_FLANGER_FEEDBACK_EPSILON 1.0e-5f
#define GEHENNA_SCVA_FLANGER_FEEDBACK_DENOMINATOR 128.0f

static inline float gehenna_scva_flanger_feedback_coefficient(
    uint8_t raw_feedback)
{
    static const int16_t numerator[
        GEHENNA_SCVA_FLANGER_FEEDBACK_RAW_MAX -
        GEHENNA_SCVA_FLANGER_FEEDBACK_RAW_MIN + 1u] = {
        -124, -121, -119, -116, -114, -111, -109, -106, -104, -101,
        -99, -96, -93, -91, -88, -86, -83, -81, -78, -76, -73, -71,
        -68, -66, -63, -60, -58, -55, -53, -50, -48, -45, -43, -40,
        -38, -35, -33, -30, -27, -25, -22, -20, -17, -15, -12, -10,
        -7, -5, -2, 0, 2, 5, 7, 10, 12, 15, 17, 20, 22, 25, 27, 30,
        33, 35, 38, 40, 43, 45, 48, 50, 53, 55, 58, 60, 63, 66, 68,
        71, 73, 76, 78, 81, 83, 86, 88, 91, 93, 96, 99, 101, 104,
        106, 109, 111, 114, 116, 119, 121, 124};
    if (raw_feedback < GEHENNA_SCVA_FLANGER_FEEDBACK_RAW_MIN)
        raw_feedback = GEHENNA_SCVA_FLANGER_FEEDBACK_RAW_MIN;
    if (raw_feedback > GEHENNA_SCVA_FLANGER_FEEDBACK_RAW_MAX)
        raw_feedback = GEHENNA_SCVA_FLANGER_FEEDBACK_RAW_MAX;
    if (raw_feedback == 64u)
        return GEHENNA_SCVA_FLANGER_FEEDBACK_EPSILON;
    return (float)numerator[raw_feedback -
                             GEHENNA_SCVA_FLANGER_FEEDBACK_RAW_MIN] /
           GEHENNA_SCVA_FLANGER_FEEDBACK_DENOMINATOR;
}

#endif
