#ifndef GEHENNA_ADEL_SCVA_EFX_CONTROLLER_H
#define GEHENNA_ADEL_SCVA_EFX_CONTROLLER_H

/*
 * SCVA's admitted controller lanes use a unipolar source multiplied by a
 * signed depth around raw 64.  This is deliberately separate from the
 * legacy effective-Level reducer: the oracle shows that several effects
 * route the result to a native target parameter (for example Rate or Pan).
 */
#include <stdint.h>

static inline uint8_t gehenna_scva_efx_controller_target(
    uint8_t base, uint8_t source, uint8_t depth)
{
    int32_t delta = (int32_t)depth - 64;
    int32_t adjustment = ((int32_t)source * delta) / 63;
    int32_t value = (int32_t)base + adjustment;
    if (value < 0) value = 0;
    if (value > 127) value = 127;
    return (uint8_t)value;
}

static inline uint8_t gehenna_scva_efx_controller_target_range(
    uint8_t base, uint8_t source, uint8_t depth,
    uint8_t minimum, uint8_t maximum)
{
    int32_t value = (int32_t)gehenna_scva_efx_controller_target(
        base, source, depth);
    if (minimum > maximum) return base;
    if (value < (int32_t)minimum) value = minimum;
    if (value > (int32_t)maximum) value = maximum;
    return (uint8_t)value;
}

#endif
