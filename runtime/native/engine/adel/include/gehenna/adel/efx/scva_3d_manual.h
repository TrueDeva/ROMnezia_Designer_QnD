#ifndef GEHENNA_ADEL_SCVA_3D_MANUAL_H
#define GEHENNA_ADEL_SCVA_3D_MANUAL_H

/*
 * Recovered static programmer boundary for SCVA 3D Manual (01 71).
 *
 * The complete azimuth sweep shows a 31-entry, four-step quantized table
 * driving coefficient cell 0x0E. Output mode independently selects the sign
 * of cell 0x152. These helpers intentionally do not implement the observed
 * stateful delay/tail or directional audio law.
 */

#include <stdint.h>

#define GEHENNA_SCVA_3D_MANUAL_AZIMUTH_RAW_MAX 127u
#define GEHENNA_SCVA_3D_MANUAL_OUTPUT_MODE_RAW_MAX 1u
#define GEHENNA_SCVA_3D_MANUAL_AZIMUTH_TABLE_LENGTH 31u
#define GEHENNA_SCVA_3D_MANUAL_OUTPUT_MODE_COEFFICIENT 3.1875f
#define GEHENNA_SCVA_3D_MANUAL_LEVEL_RAW_MAX 127u

static inline float gehenna_scva_3d_manual_azimuth_coefficient(
    uint8_t raw_azimuth)
{
    static const float table[GEHENNA_SCVA_3D_MANUAL_AZIMUTH_TABLE_LENGTH] = {
        0.0625f,  -0.0625f, -0.1875f, -0.34375f, -0.46875f, -0.59375f,
        -0.71875f, -0.875f, -1.0f,    -1.125f,   -1.28125f, -1.40625f,
        -1.53125f, -1.65625f, -1.8125f, -1.9375f, 1.9375f,  1.8125f,
        1.65625f, 1.53125f,  1.40625f,  1.28125f, 1.125f,   1.0f,
        0.875f,   0.71875f, 0.59375f, 0.46875f, 0.34375f, 0.1875f,
        0.0625f};
    uint32_t bucket;

    /* The first and final buckets contain six values; the interior buckets
     * contain four. This is the observed quantizer, not an interpolation. */
    if (raw_azimuth < 6u)
        bucket = 0u;
    else {
        bucket = ((uint32_t)raw_azimuth - 2u) / 4u;
        if (bucket >= GEHENNA_SCVA_3D_MANUAL_AZIMUTH_TABLE_LENGTH)
            bucket = GEHENNA_SCVA_3D_MANUAL_AZIMUTH_TABLE_LENGTH - 1u;
    }
    return table[bucket];
}

static inline float gehenna_scva_3d_manual_output_mode_coefficient(
    uint8_t raw_mode)
{
    if (raw_mode == 0u)
        return GEHENNA_SCVA_3D_MANUAL_OUTPUT_MODE_COEFFICIENT;
    if (raw_mode == 1u)
        return -GEHENNA_SCVA_3D_MANUAL_OUTPUT_MODE_COEFFICIENT;
    return 0.0f;
}

/* Level programs the same gain table at coefficient cells 0x00 and 0x170.
 * The table is quantized in 1/128 steps, with raw zero using SCCore's
 * anti-denormal floor. Keeping the complete 128-entry map here avoids
 * reconstructing the irregular upper-range rounding from a guessed curve. */
static inline float gehenna_scva_3d_manual_level_coefficient(
    uint8_t raw_level)
{
    static const uint8_t numerator[GEHENNA_SCVA_3D_MANUAL_LEVEL_RAW_MAX + 1u] = {
          0u,   1u,   1u,   2u,   3u,   4u,   4u,   5u,   6u,   6u,   7u,   8u,   9u,   9u,  10u,  11u,
         12u,  12u,  13u,  14u,  15u,  15u,  16u,  17u,  18u,  19u,  19u,  20u,  21u,  22u,  23u,  23u,
         24u,  25u,  26u,  27u,  28u,  28u,  29u,  30u,  31u,  32u,  33u,  34u,  34u,  35u,  36u,  37u,
         38u,  39u,  40u,  41u,  42u,  43u,  44u,  44u,  45u,  46u,  47u,  48u,  49u,  50u,  51u,  52u,
         53u,  54u,  55u,  56u,  57u,  58u,  59u,  60u,  61u,  62u,  63u,  64u,  65u,  66u,  67u,  68u,
         70u,  71u,  72u,  73u,  74u,  75u,  76u,  77u,  78u,  79u,  81u,  82u,  83u,  84u,  85u,  86u,
         87u,  89u,  90u,  91u,  92u,  93u,  95u,  96u,  97u,  98u,  99u, 101u, 102u, 103u, 104u, 106u,
        107u, 108u, 110u, 111u, 112u, 114u, 115u, 116u, 117u, 119u, 120u, 122u, 123u, 124u, 126u, 127u};
    if (raw_level == 0u)
        return 1.0e-5f;
    return (float)numerator[raw_level] / 128.0f;
}

#endif
