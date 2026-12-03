#ifndef GEHENNA_ADEL_SCVA_FLANGER_RATE_H
#define GEHENNA_ADEL_SCVA_FLANGER_RATE_H

/*
 * Evidence-backed SCVA Stereo Flanger rate programmer (raw slot 4,
 * 01 23). The complete oracle sweep changes only coefficient cell 0x38.
 * It is a monotonic, piecewise-quantized fixed-point map, so keep it as a
 * table rather than reconstructing decimal rate breakpoints.
 */

#include <stdint.h>

#define GEHENNA_SCVA_FLANGER_RATE_RAW_MAX 127u
#define GEHENNA_SCVA_FLANGER_RATE_DENOMINATOR 16384.0f

static inline float gehenna_scva_flanger_rate_coefficient(
    uint8_t raw_rate)
{
    static const uint16_t numerator[
        GEHENNA_SCVA_FLANGER_RATE_RAW_MAX + 1u] = {
        104u, 208u, 312u, 416u, 524u, 628u, 732u, 836u, 940u, 1048u,
        1152u, 1256u, 1360u, 1468u, 1572u, 1676u, 1780u, 1884u, 1992u,
        2096u, 2200u, 2304u, 2408u, 2516u, 2620u, 2724u, 2828u, 2936u,
        3040u, 3144u, 3248u, 3352u, 3460u, 3564u, 3668u, 3772u, 3876u,
        3984u, 4088u, 4192u, 4296u, 4404u, 4508u, 4612u, 4716u, 4820u,
        4928u, 5032u, 5136u, 5240u, 5344u, 5452u, 5556u, 5660u, 5764u,
        5872u, 5976u, 6080u, 6184u, 6288u, 6396u, 6500u, 6604u, 6708u,
        6812u, 6920u, 7024u, 7128u, 7232u, 7340u, 7444u, 7548u, 7652u,
        7756u, 7864u, 7968u, 8072u, 8176u, 8280u, 8388u, 8492u, 8596u,
        8700u, 8808u, 8912u, 9016u, 9120u, 9224u, 9332u, 9436u, 9540u,
        9644u, 9748u, 9856u, 9960u, 10064u, 10168u, 10276u, 10380u,
        10484u, 10692u, 10904u, 11112u, 11324u, 11532u, 11744u, 11952u,
        12160u, 12372u, 12580u, 12792u, 13000u, 13212u, 13420u, 13628u,
        13840u, 14048u, 14260u, 14468u, 14680u, 15728u, 16776u, 17824u,
        18872u, 19920u, 20968u, 20968u, 20968u};
    if (raw_rate > GEHENNA_SCVA_FLANGER_RATE_RAW_MAX)
        raw_rate = GEHENNA_SCVA_FLANGER_RATE_RAW_MAX;
    return (float)numerator[raw_rate] /
           GEHENNA_SCVA_FLANGER_RATE_DENOMINATOR;
}

#endif
