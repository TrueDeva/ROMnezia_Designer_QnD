#ifndef QND_MU10_WAVE_ADDRESS_CANDIDATE_H
#define QND_MU10_WAVE_ADDRESS_CANDIDATE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct qnd_mu10_row_wave_candidate_result {
    uint8_t raw_start_bytes[2];
    uint8_t raw_loop_bytes[2];
    uint32_t candidate_offset;
} qnd_mu10_row_wave_candidate_result;

enum {
    QND_MU10_ROW_WAVE_CANDIDATE_OK = 0,
    QND_MU10_ROW_WAVE_CANDIDATE_NULL = 1,
    QND_MU10_ROW_WAVE_CANDIDATE_SHORT_ROW = 2,
    QND_MU10_ROW_WAVE_CANDIDATE_OVERLAP = 3
};

/* Preserve the raw row bytes at +4..+5 and +7..+8, plus extract the raw
   big-endian 24-bit value at +9..+11. The start/loop bytes are kept separate:
   neither atomic register writes nor SWP00 semantics are inferred. The result
   must not overlap the selected-row input. */
int qnd_mu10_row_wave_candidate_extract(
    const uint8_t *selected_row, size_t selected_row_size,
    qnd_mu10_row_wave_candidate_result *result);

#ifdef __cplusplus
}
#endif

#endif
