#ifndef GEHENNA_ADEL_SCVA_FLANGER_DEPTH_H
#define GEHENNA_ADEL_SCVA_FLANGER_DEPTH_H

/*
 * Evidence-backed SCVA Stereo Flanger depth programmer (raw slot 5,
 * 01 23). The oracle maps Depth to identical coefficient cells 0x47 and
 * 0x89. The map is a complete fixed-point table with a separate epsilon
 * reset endpoint; it is not a claim about the unresolved modulation state.
 */

#include <stdint.h>

#define GEHENNA_SCVA_FLANGER_DEPTH_RAW_MAX 127u
#define GEHENNA_SCVA_FLANGER_DEPTH_EPSILON 1.0e-5f
#define GEHENNA_SCVA_FLANGER_DEPTH_DENOMINATOR 32768.0f

static inline float gehenna_scva_flanger_depth_coefficient(
    uint8_t raw_depth)
{
    static const uint16_t numerator[
        GEHENNA_SCVA_FLANGER_DEPTH_RAW_MAX + 1u] = {
        0u, 8u, 17u, 26u, 35u, 43u, 52u, 61u, 70u, 79u, 89u, 98u, 107u,
        116u, 126u, 135u, 144u, 154u, 163u, 173u, 183u, 192u, 202u, 212u,
        222u, 232u, 242u, 252u, 262u, 272u, 282u, 292u, 303u, 313u, 323u,
        334u, 344u, 355u, 366u, 376u, 387u, 398u, 409u, 420u, 431u, 442u,
        453u, 464u, 475u, 486u, 498u, 509u, 521u, 532u, 544u, 555u, 567u,
        579u, 591u, 603u, 615u, 627u, 639u, 651u, 663u, 676u, 688u, 701u,
        713u, 726u, 738u, 751u, 764u, 777u, 790u, 803u, 816u, 829u, 842u,
        856u, 869u, 882u, 896u, 909u, 923u, 937u, 951u, 965u, 979u, 993u,
        1007u, 1021u, 1035u, 1050u, 1064u, 1079u, 1093u, 1108u, 1123u,
        1137u, 1152u, 1167u, 1182u, 1198u, 1213u, 1228u, 1244u, 1259u,
        1275u, 1290u, 1306u, 1322u, 1338u, 1354u, 1370u, 1386u, 1402u,
        1419u, 1435u, 1452u, 1468u, 1485u, 1502u, 1519u, 1536u, 1553u,
        1570u, 1588u};
    if (raw_depth == 0u)
        return GEHENNA_SCVA_FLANGER_DEPTH_EPSILON;
    if (raw_depth > GEHENNA_SCVA_FLANGER_DEPTH_RAW_MAX)
        raw_depth = GEHENNA_SCVA_FLANGER_DEPTH_RAW_MAX;
    return (float)numerator[raw_depth] /
           GEHENNA_SCVA_FLANGER_DEPTH_DENOMINATOR;
}

#endif
