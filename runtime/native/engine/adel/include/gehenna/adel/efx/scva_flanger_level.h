#ifndef GEHENNA_ADEL_SCVA_FLANGER_LEVEL_H
#define GEHENNA_ADEL_SCVA_FLANGER_LEVEL_H

/* Evidence-backed SCVA Stereo Flanger Level programmer (raw slot 22,
 * 01 23). The legal domain is 0..127. Cells 0x00 and 0x170 carry the same
 * 1/128 quantized gain map recovered independently for SCVA 3D Manual. This
 * helper captures the shared programmer law only; it does not imply that the
 * two effects share an audio processor or state model. */

#include "gehenna/adel/efx/scva_level_curve.h"

#define GEHENNA_SCVA_FLANGER_LEVEL_RAW_MAX 127u
#define GEHENNA_SCVA_FLANGER_LEVEL_EPSILON 1.0e-5f
#define GEHENNA_SCVA_FLANGER_LEVEL_DENOMINATOR 128.0f

static inline float gehenna_scva_flanger_level_coefficient(uint8_t raw_level)
{
    return gehenna_scva_level_coefficient(raw_level);
}

#endif
