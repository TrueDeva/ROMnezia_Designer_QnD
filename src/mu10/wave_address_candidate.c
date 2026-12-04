#include "wave_address_candidate.h"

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

int qnd_mu10_row_wave_candidate_extract(
    const uint8_t *selected_row, size_t selected_row_size,
    qnd_mu10_row_wave_candidate_result *result) {
    qnd_mu10_row_wave_candidate_result next;

    if (selected_row == NULL || result == NULL) {
        return QND_MU10_ROW_WAVE_CANDIDATE_NULL;
    }
    if (qnd_mu10_ranges_overlap(result, sizeof(*result), selected_row,
            selected_row_size)) {
        return QND_MU10_ROW_WAVE_CANDIDATE_OVERLAP;
    }
    if (selected_row_size < 12U) {
        return QND_MU10_ROW_WAVE_CANDIDATE_SHORT_ROW;
    }

    next.raw_start_bytes[0] = selected_row[4U];
    next.raw_start_bytes[1] = selected_row[5U];
    next.raw_loop_bytes[0] = selected_row[7U];
    next.raw_loop_bytes[1] = selected_row[8U];
    next.candidate_offset =
        ((uint32_t)selected_row[9U] << 16) |
        ((uint32_t)selected_row[10U] << 8) |
        (uint32_t)selected_row[11U];
    *result = next;
    return QND_MU10_ROW_WAVE_CANDIDATE_OK;
}
