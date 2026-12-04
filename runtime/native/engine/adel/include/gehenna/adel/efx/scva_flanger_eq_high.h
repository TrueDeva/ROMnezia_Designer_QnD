#ifndef GEHENNA_ADEL_SCVA_FLANGER_EQ_HIGH_H
#define GEHENNA_ADEL_SCVA_FLANGER_EQ_HIGH_H

/*
 * Evidence-backed SCVA Stereo Flanger high-EQ gain programmer (raw slot 20,
 * 01 23, GS 40 03 14).  The legal domain is 52..76.  Cells 0x6F/0x71/0x73
 * are duplicated at 0xB2/0xB4/0xB6.  Values are retained as measured floats;
 * this is a programmer surface, not a complete EQ or Flanger implementation.
 */

#include <stdint.h>

#define GEHENNA_SCVA_FLANGER_EQ_HIGH_RAW_MIN 52u
#define GEHENNA_SCVA_FLANGER_EQ_HIGH_RAW_MAX 76u
#define GEHENNA_SCVA_FLANGER_EQ_HIGH_EPSILON 1.0e-5f

typedef struct gehenna_scva_flanger_eq_high_coefficients {
    float first;
    float middle;
    float third;
} gehenna_scva_flanger_eq_high_coefficients;

static inline gehenna_scva_flanger_eq_high_coefficients
gehenna_scva_flanger_eq_high_coefficients_for(uint8_t raw_gain)
{
    static const gehenna_scva_flanger_eq_high_coefficients table[25u] = {
        {0.11291504f, 0.4691162f, 0.41799927f},
        {0.09118652f, 0.49084473f, 0.41799927f},
        {0.06680298f, 0.5152588f, 0.41799927f},
        {0.03942871f, 0.54260254f, 0.41799927f},
        {0.008758545f, 0.5732422f, 0.41799927f},
        {-0.0256958f, 0.607666f, 0.41799927f},
        {-0.064331055f, 0.6463623f, 0.41799927f},
        {-0.10769653f, 0.68969727f, 0.41799927f},
        {-0.15634155f, 0.7384033f, 0.41799927f},
        {-0.2109375f, 0.79296875f, 0.41799927f},
        {-0.27218628f, 0.854126f, 0.41799927f},
        {-0.34088135f, 0.92285156f, 0.41799927f},
        {GEHENNA_SCVA_FLANGER_EQ_HIGH_EPSILON, 1.0f,
         GEHENNA_SCVA_FLANGER_EQ_HIGH_EPSILON},
        {-0.45291138f, 1.0834961f, 0.36938477f},
        {-0.48934937f, 1.1706543f, 0.31863403f},
        {-0.52716064f, 1.2611084f, 0.26602173f},
        {-0.5661316f, 1.3543701f, 0.21176147f},
        {-0.6060486f, 1.4499512f, 0.15615845f},
        {-0.646698f, 1.5471191f, 0.09954834f},
        {-0.6878357f, 1.6455078f, 0.042266846f},
        {-0.7291565f, 1.7443848f, -0.015258789f},
        {-0.77041626f, 1.8431396f, -0.07269287f},
        {-0.8113098f, 1.940918f, -0.12963867f},
        {-0.85162354f, 2.0373535f, -0.1857605f},
        {-0.89105225f, 2.1317139f, -0.24069214f}};
    if (raw_gain < GEHENNA_SCVA_FLANGER_EQ_HIGH_RAW_MIN)
        raw_gain = GEHENNA_SCVA_FLANGER_EQ_HIGH_RAW_MIN;
    if (raw_gain > GEHENNA_SCVA_FLANGER_EQ_HIGH_RAW_MAX)
        raw_gain = GEHENNA_SCVA_FLANGER_EQ_HIGH_RAW_MAX;
    return table[raw_gain - GEHENNA_SCVA_FLANGER_EQ_HIGH_RAW_MIN];
}

#endif
