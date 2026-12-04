#ifndef QND_MU10_THRESHOLD_SOURCE_H
#define QND_MU10_THRESHOLD_SOURCE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct qnd_mu10_threshold_source_inputs {
    uint8_t descriptor_threshold;
    uint8_t event_key;
    uint8_t lookup_scale;
    uint16_t divisor;
} qnd_mu10_threshold_source_inputs;

typedef struct qnd_mu10_threshold_source_result {
    int16_t signed_delta;
    uint8_t magnitude;
    uint16_t product;
    uint8_t quotient;
    uint16_t remainder;
    uint8_t adjusted_threshold;
} qnd_mu10_threshold_source_result;

enum {
    QND_MU10_THRESHOLD_SOURCE_OK = 0,
    QND_MU10_THRESHOLD_SOURCE_NULL = 1,
    QND_MU10_THRESHOLD_SOURCE_ZERO_DIVISOR = 2,
    QND_MU10_THRESHOLD_SOURCE_UNQUALIFIED_REMAINDER = 3,
    QND_MU10_THRESHOLD_SOURCE_QUOTIENT_RANGE = 4,
    QND_MU10_THRESHOLD_SOURCE_THRESHOLD_RANGE = 5,
    QND_MU10_THRESHOLD_SOURCE_OVERLAP = 6
};

/* Bounded index-0 arithmetic reconstructed from the MU-10 same-route
   software-reference packet. Nonzero remainders are deliberately unsupported.
   The result must not overlap the input structure. */
int qnd_mu10_threshold_source_adjust(
    const qnd_mu10_threshold_source_inputs *inputs,
    qnd_mu10_threshold_source_result *result);

#ifdef __cplusplus
}
#endif

#endif
