#include "threshold_source.h"

#include <stddef.h>

static int qnd_mu10_ranges_overlap(
    const void *left,
    const size_t left_bytes,
    const void *right,
    const size_t right_bytes) {
    const uintptr_t left_address = (uintptr_t)left;
    const uintptr_t right_address = (uintptr_t)right;

    if (left_bytes == 0U || right_bytes == 0U) {
        return 0;
    }
    if (left_address <= right_address) {
        return (right_address - left_address) < left_bytes;
    }
    return (left_address - right_address) < right_bytes;
}

int qnd_mu10_threshold_source_adjust(
    const qnd_mu10_threshold_source_inputs *inputs,
    qnd_mu10_threshold_source_result *result) {
    qnd_mu10_threshold_source_result next;
    uint8_t delta_byte;
    int32_t delta;
    uint32_t magnitude;
    uint32_t product;
    uint32_t quotient;
    uint32_t remainder;
    int32_t adjusted;

    if (inputs == NULL || result == NULL) {
        return QND_MU10_THRESHOLD_SOURCE_NULL;
    }
    if (qnd_mu10_ranges_overlap(result, sizeof(*result), inputs, sizeof(*inputs))) {
        return QND_MU10_THRESHOLD_SOURCE_OVERLAP;
    }
    delta_byte = (uint8_t)(inputs->event_key - inputs->descriptor_threshold);
    if (inputs->divisor == 0U) {
        return QND_MU10_THRESHOLD_SOURCE_ZERO_DIVISOR;
    }

    delta = delta_byte < UINT8_C(0x80)
        ? (int32_t)delta_byte
        : (int32_t)delta_byte - INT32_C(256);
    magnitude = (uint32_t)(delta < 0 ? -delta : delta);
    product = magnitude * (uint32_t)inputs->lookup_scale;
    quotient = product / (uint32_t)inputs->divisor;
    remainder = product % (uint32_t)inputs->divisor;
    if (remainder != 0U) {
        return QND_MU10_THRESHOLD_SOURCE_UNQUALIFIED_REMAINDER;
    }
    if (quotient > UINT8_MAX) {
        return QND_MU10_THRESHOLD_SOURCE_QUOTIENT_RANGE;
    }

    adjusted = (int32_t)inputs->descriptor_threshold +
        (delta < 0 ? -(int32_t)quotient : (int32_t)quotient);
    if (adjusted < 0 || adjusted > INT32_C(127)) {
        return QND_MU10_THRESHOLD_SOURCE_THRESHOLD_RANGE;
    }

    next.signed_delta = (int16_t)delta;
    next.magnitude = (uint8_t)magnitude;
    next.product = (uint16_t)product;
    next.quotient = (uint8_t)quotient;
    next.remainder = (uint16_t)remainder;
    next.adjusted_threshold = (uint8_t)adjusted;
    *result = next;
    return QND_MU10_THRESHOLD_SOURCE_OK;
}
