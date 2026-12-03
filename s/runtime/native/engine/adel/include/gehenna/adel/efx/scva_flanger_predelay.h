#ifndef GEHENNA_ADEL_SCVA_FLANGER_PREDELAY_H
#define GEHENNA_ADEL_SCVA_FLANGER_PREDELAY_H

/*
 * Evidence-backed SCVA Stereo Flanger pre-delay programmer (raw slot 3,
 * 01 23). The four observed coefficient cells split into a base pair
 * (0x45/0x4A) and an offset pair (0x87/0x8C), where the latter is exactly
 * 2.0 + base. The map is intentionally table-driven: the upper range is
 * piecewise quantized and raw zero is a distinct epsilon endpoint.
 */

#include <stdint.h>

#define GEHENNA_SCVA_FLANGER_PREDELAY_RAW_MAX 127u
#define GEHENNA_SCVA_FLANGER_PREDELAY_EPSILON 1.0e-5f
#define GEHENNA_SCVA_FLANGER_PREDELAY_DENOMINATOR 8192.0f
#define GEHENNA_SCVA_FLANGER_PREDELAY_OFFSET 2.0f

static inline float gehenna_scva_flanger_predelay_base_coefficient(
    uint8_t raw_predelay)
{
    static const uint16_t numerator[
        GEHENNA_SCVA_FLANGER_PREDELAY_RAW_MAX + 1u] = {
        0u, 3u, 6u, 9u, 12u, 16u, 19u, 22u, 25u, 28u, 32u, 35u, 38u,
        41u, 44u, 48u, 51u, 54u, 57u, 60u, 64u, 67u, 70u, 73u, 76u,
        80u, 83u, 86u, 89u, 92u, 96u, 99u, 102u, 105u, 108u, 112u, 115u,
        118u, 121u, 124u, 128u, 131u, 134u, 137u, 140u, 144u, 147u, 150u,
        153u, 156u, 160u, 176u, 192u, 208u, 224u, 240u, 256u, 272u, 288u,
        304u, 320u, 352u, 384u, 416u, 448u, 480u, 512u, 544u, 576u, 608u,
        640u, 672u, 704u, 736u, 768u, 800u, 832u, 864u, 896u, 928u, 960u,
        992u, 1024u, 1056u, 1088u, 1120u, 1152u, 1184u, 1216u, 1248u,
        1280u, 1312u, 1344u, 1376u, 1408u, 1440u, 1472u, 1504u, 1536u,
        1568u, 1600u, 1664u, 1728u, 1792u, 1856u, 1920u, 1984u, 2048u,
        2112u, 2176u, 2240u, 2304u, 2368u, 2432u, 2496u, 2560u, 2624u,
        2688u, 2752u, 2816u, 2880u, 2944u, 3008u, 3072u, 3136u, 3200u,
        3200u, 3200u};
    if (raw_predelay == 0u)
        return GEHENNA_SCVA_FLANGER_PREDELAY_EPSILON;
    return (float)numerator[raw_predelay] /
           GEHENNA_SCVA_FLANGER_PREDELAY_DENOMINATOR;
}

static inline float gehenna_scva_flanger_predelay_offset_coefficient(
    uint8_t raw_predelay)
{
    return GEHENNA_SCVA_FLANGER_PREDELAY_OFFSET +
           gehenna_scva_flanger_predelay_base_coefficient(raw_predelay) -
           (raw_predelay == 0u ? GEHENNA_SCVA_FLANGER_PREDELAY_EPSILON : 0.0f);
}

#endif
