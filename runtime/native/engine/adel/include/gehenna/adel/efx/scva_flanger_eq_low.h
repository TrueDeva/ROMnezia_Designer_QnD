#ifndef GEHENNA_ADEL_SCVA_FLANGER_EQ_LOW_H
#define GEHENNA_ADEL_SCVA_FLANGER_EQ_LOW_H

/*
 * Evidence-backed SCVA Stereo Flanger low-EQ gain programmer (raw slot 19,
 * 01 23, GS 40 03 13).  The legal domain is 52..76.  Cells 0x69/0x6B/0x6D
 * are duplicated at 0xAC/0xAE/0xB0.  The values are retained as measured
 * floats because this surface is not a simple fixed-point gain law.
 * Filter state, placement, and the Flanger audio model remain unresolved.
 */

#include <stdint.h>

#define GEHENNA_SCVA_FLANGER_EQ_LOW_RAW_MIN 52u
#define GEHENNA_SCVA_FLANGER_EQ_LOW_RAW_MAX 76u
#define GEHENNA_SCVA_FLANGER_EQ_LOW_EPSILON 1.0e-5f

typedef struct gehenna_scva_flanger_eq_low_coefficients {
    float first;
    float middle;
    float third;
} gehenna_scva_flanger_eq_low_coefficients;

static inline gehenna_scva_flanger_eq_low_coefficients
gehenna_scva_flanger_eq_low_coefficients_for(uint8_t raw_gain)
{
    static const gehenna_scva_flanger_eq_low_coefficients table[25u] = {
        {-0.97299194f, 0.9838867f, 0.95684814f},
        {-0.97232056f, 0.9844971f, 0.95684814f},
        {-0.97158813f, 0.9852295f, 0.95684814f},
        {-0.97076416f, 0.986084f, 0.95684814f},
        {-0.9698181f, 0.98706055f, 0.95684814f},
        {-0.9687805f, 0.9880371f, 0.95684814f},
        {-0.96759033f, 0.9892578f, 0.95684814f},
        {-0.9662781f, 0.9906006f, 0.95684814f},
        {-0.96481323f, 0.9920654f, 0.95684814f},
        {-0.96313477f, 0.99365234f, 0.95684814f},
        {-0.9612732f, 0.99560547f, 0.95684814f},
        {-0.9591675f, 0.99768066f, 0.95684814f},
        {GEHENNA_SCVA_FLANGER_EQ_LOW_EPSILON, 1.0f,
         GEHENNA_SCVA_FLANGER_EQ_LOW_EPSILON},
        {-0.9590759f, 1.0023193f, 0.9614258f},
        {-0.9610901f, 1.0045166f, 0.96554565f},
        {-0.9628906f, 1.0063477f, 0.9692383f},
        {-0.96450806f, 1.0080566f, 0.9725342f},
        {-0.9659729f, 1.0095215f, 0.9754944f},
        {-0.96725464f, 1.0108643f, 0.9781189f},
        {-0.9683838f, 1.012085f, 0.98049927f},
        {-0.9694214f, 1.0131836f, 0.98257446f},
        {-0.9703369f, 1.0141602f, 0.98446655f},
        {-0.9711609f, 1.0150146f, 0.986145f},
        {-0.9718933f, 1.0157471f, 0.9876404f},
        {-0.9725647f, 1.0164795f, 0.98898315f}};
    if (raw_gain < GEHENNA_SCVA_FLANGER_EQ_LOW_RAW_MIN)
        raw_gain = GEHENNA_SCVA_FLANGER_EQ_LOW_RAW_MIN;
    if (raw_gain > GEHENNA_SCVA_FLANGER_EQ_LOW_RAW_MAX)
        raw_gain = GEHENNA_SCVA_FLANGER_EQ_LOW_RAW_MAX;
    return table[raw_gain - GEHENNA_SCVA_FLANGER_EQ_LOW_RAW_MIN];
}

#endif
