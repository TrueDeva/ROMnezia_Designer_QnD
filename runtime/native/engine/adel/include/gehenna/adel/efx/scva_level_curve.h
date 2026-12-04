#ifndef GEHENNA_ADEL_EFX_SCVA_LEVEL_CURVE_H
#define GEHENNA_ADEL_EFX_SCVA_LEVEL_CURVE_H

#include <stdint.h>

/* One canonical copy of the measured SCVA 7-bit Level programmer. Keep this
 * header C-compatible: the C11 backend and the C++ ADEL facades must consume
 * the same table so a future evidence refresh cannot silently drift one side. */
#define GEHENNA_SCVA_LEVEL_CURVE_SIZE 128u

static const uint8_t gehenna_scva_level_curve_q7[
    GEHENNA_SCVA_LEVEL_CURVE_SIZE] = {
    0, 1, 1, 2, 3, 4, 4, 5, 6, 6, 7, 8, 9, 9, 10, 11,
    12, 12, 13, 14, 15, 15, 16, 17, 18, 19, 19, 20, 21, 22, 23, 23,
    24, 25, 26, 27, 28, 28, 29, 30, 31, 32, 33, 34, 34, 35, 36, 37,
    38, 39, 40, 41, 42, 43, 44, 44, 45, 46, 47, 48, 49, 50, 51, 52,
    53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68,
    70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 81, 82, 83, 84, 85, 86,
    87, 89, 90, 91, 92, 93, 95, 96, 97, 98, 99, 101, 102, 103, 104, 106,
    107, 108, 110, 111, 112, 114, 115, 116, 117, 119, 120, 122, 123, 124, 126, 127
};

#if defined(__cplusplus)
static_assert(sizeof(gehenna_scva_level_curve_q7) /
                  sizeof(gehenna_scva_level_curve_q7[0]) ==
                  GEHENNA_SCVA_LEVEL_CURVE_SIZE,
              "SCVA Level curve must contain all 128 raw values");
#else
_Static_assert(sizeof(gehenna_scva_level_curve_q7) /
                   sizeof(gehenna_scva_level_curve_q7[0]) ==
                   GEHENNA_SCVA_LEVEL_CURVE_SIZE,
               "SCVA Level curve must contain all 128 raw values");
#endif

static inline float gehenna_scva_level_coefficient(uint8_t raw_level) {
    if (raw_level > 127u) raw_level = 127u;
    if (raw_level == 0u) return 1.0e-5f;
    return (float)gehenna_scva_level_curve_q7[raw_level] / 128.0f;
}

#endif
