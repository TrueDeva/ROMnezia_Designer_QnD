#ifndef GEHENNA_ADEL_SCVA_FLANGER_CUTOFF_H
#define GEHENNA_ADEL_SCVA_FLANGER_CUTOFF_H

/*
 * Evidence-backed SCVA Stereo Flanger pre-filter/cutoff programmer
 * (01 23, GS 40 03 03/04).  Cutoff is quantized into sixteen eight-value
 * buckets.  The three pre-filter selector values program distinct six-cell
 * surfaces, with the two banks (0x24..0x26 and 0x2D..0x2F) duplicated.
 * This helper captures the programmer coefficients only; filter state,
 * placement, and the Flanger delay/history law remain unresolved.
 */

#include <stdint.h>

#define GEHENNA_SCVA_FLANGER_PREFILTER_RAW_MAX 2u
#define GEHENNA_SCVA_FLANGER_CUTOFF_RAW_MAX 127u
#define GEHENNA_SCVA_FLANGER_CUTOFF_BUCKET_COUNT 16u
#define GEHENNA_SCVA_FLANGER_CUTOFF_BUCKET_WIDTH 8u
#define GEHENNA_SCVA_FLANGER_CUTOFF_EPSILON 1.0e-5f
#define GEHENNA_SCVA_FLANGER_CUTOFF_DENOMINATOR 128.0f

typedef struct gehenna_scva_flanger_cutoff_coefficients {
    float first;
    float second;
    float pole;
} gehenna_scva_flanger_cutoff_coefficients;

static inline float gehenna_scva_flanger_cutoff_value(int16_t numerator)
{
    return numerator == 0
               ? GEHENNA_SCVA_FLANGER_CUTOFF_EPSILON
               : (float)numerator / GEHENNA_SCVA_FLANGER_CUTOFF_DENOMINATOR;
}

static inline gehenna_scva_flanger_cutoff_coefficients
gehenna_scva_flanger_cutoff_coefficients_for(uint8_t raw_prefilter,
                                             uint8_t raw_cutoff)
{
    /* Numerators for cells 0x24/0x25/0x26; 0x2D/0x2E/0x2F duplicate them. */
    static const int16_t numerator[3u][GEHENNA_SCVA_FLANGER_CUTOFF_BUCKET_COUNT][3u] = {
        {
            {127, 0, 0}, {127, 0, 0}, {127, 0, 0}, {127, 0, 0},
            {127, 0, 0}, {127, 0, 0}, {127, 0, 0}, {127, 0, 0},
            {127, 0, 0}, {127, 0, 0}, {127, 0, 0}, {127, 0, 0},
            {127, 0, 0}, {127, 0, 0}, {127, 0, 0}, {127, 0, 0}
        },
        {
            {3, 3, 122}, {4, 4, 120}, {5, 5, 118}, {6, 6, 116},
            {7, 7, 113}, {9, 9, 109}, {11, 11, 105}, {14, 14, 100},
            {18, 18, 93}, {21, 21, 86}, {26, 26, 77}, {31, 31, 66},
            {37, 37, 53}, {45, 45, 39}, {53, 53, 22}, {64, 64, 0}
        },
        {
            {125, -125, 122}, {124, -124, 120}, {123, -123, 118},
            {122, -122, 116}, {121, -121, 113}, {119, -119, 109},
            {117, -117, 105}, {114, -114, 100}, {110, -110, 93},
            {107, -107, 86}, {102, -102, 77}, {97, -97, 66},
            {91, -91, 53}, {83, -83, 39}, {75, -75, 22},
            {64, -64, 0}
        }
    };
    const uint8_t prefilter = raw_prefilter <=
                                      GEHENNA_SCVA_FLANGER_PREFILTER_RAW_MAX
                                  ? raw_prefilter
                                  : GEHENNA_SCVA_FLANGER_PREFILTER_RAW_MAX;
    const uint8_t bucket = raw_cutoff /
                           GEHENNA_SCVA_FLANGER_CUTOFF_BUCKET_WIDTH;
    const uint8_t index = bucket < GEHENNA_SCVA_FLANGER_CUTOFF_BUCKET_COUNT
                              ? bucket
                              : GEHENNA_SCVA_FLANGER_CUTOFF_BUCKET_COUNT - 1u;
    const int16_t* row = numerator[prefilter][index];
    gehenna_scva_flanger_cutoff_coefficients result = {
        gehenna_scva_flanger_cutoff_value(row[0]),
        gehenna_scva_flanger_cutoff_value(row[1]),
        gehenna_scva_flanger_cutoff_value(row[2])};
    return result;
}

#endif
