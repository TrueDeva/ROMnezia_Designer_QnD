#include "rom_voice_data_candidate.h"

#include "mu10_selected_row_stage.h"
#error Experimental MU-10 selector inputs are outside this source projection.
#include "mu10_selector_threshold.h"
#include "threshold_source.h"
#include "wave_address_candidate.h"

#include <string.h>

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

int qnd_mu10_rom_voice_data_candidate(
    const qnd_mu10_rom_voice_data_inputs *inputs,
    qnd_mu10_rom_voice_data_result *result) {
    static const uint8_t stage_offsets[QND_MU10_ROM_STAGE_FIELD_COUNT] = {
        0x02U, 0x03U, 0x1CU, 0x1DU, 0x15U, 0x16U, 0x17U, 0x18U
    };
    qnd_mu10_rom_voice_data_result next;
    qnd_mu10_threshold_source_inputs source_inputs;
    qnd_mu10_threshold_source_result source_result;
    mu10_selector_threshold_inputs selector_inputs;
    mu10_selector_row_selection selection;
    qnd_mu10_row_wave_candidate_result wave_candidate;
    uint8_t selector_threshold;
    uint8_t staging[QND_MU10_ROM_STAGE_BYTES] = {0U};
    size_t descriptor_offset;
    size_t row_offset;
    size_t index;

    if (inputs == NULL || result == NULL || inputs->control_rom == NULL ||
        inputs->wave_rom == NULL) {
        return QND_MU10_ROM_VOICE_DATA_NULL;
    }
    if (qnd_mu10_ranges_overlap(result, sizeof(*result), inputs, sizeof(*inputs)) ||
        qnd_mu10_ranges_overlap(result, sizeof(*result),
            inputs->control_rom, inputs->control_rom_bytes) ||
        qnd_mu10_ranges_overlap(result, sizeof(*result),
            inputs->wave_rom, inputs->wave_rom_bytes)) {
        return QND_MU10_ROM_VOICE_DATA_OVERLAP;
    }

    descriptor_offset = (size_t)inputs->descriptor_rom_offset;
    if (descriptor_offset > inputs->control_rom_bytes ||
        inputs->control_rom_bytes - descriptor_offset <
            QND_MU10_ROM_DESCRIPTOR_MIN_BYTES ||
        inputs->control_rom_bytes <= QND_MU10_ROM_DESCRIPTOR_SCALE_TABLE_OFFSET) {
        return QND_MU10_ROM_VOICE_DATA_DESCRIPTOR_BOUNDS;
    }

    memset(&next, 0, sizeof(next));
    next.descriptor_rom_offset = inputs->descriptor_rom_offset;
    next.selector_bytes[0] = inputs->control_rom[descriptor_offset +
        QND_MU10_ROM_DESCRIPTOR_SELECTOR_OFFSET];
    next.selector_bytes[1] = inputs->control_rom[descriptor_offset +
        QND_MU10_ROM_DESCRIPTOR_SELECTOR_OFFSET + 1U];
    next.descriptor_plus_0f = inputs->control_rom[descriptor_offset + 0x0FU];
    next.descriptor_plus_11 = inputs->control_rom[descriptor_offset +
        QND_MU10_ROM_DESCRIPTOR_INDEX_OFFSET];
    next.descriptor_plus_12 = inputs->control_rom[descriptor_offset +
        QND_MU10_ROM_DESCRIPTOR_THRESHOLD_OFFSET];

    if (next.descriptor_plus_11 != 0U) {
        return QND_MU10_ROM_VOICE_DATA_UNSUPPORTED_DESCRIPTOR_INDEX;
    }

    source_inputs.descriptor_threshold = next.descriptor_plus_12;
    source_inputs.event_key = inputs->event_key;
    source_inputs.lookup_scale = inputs->control_rom[
        QND_MU10_ROM_DESCRIPTOR_SCALE_TABLE_OFFSET];
    source_inputs.divisor = QND_MU10_ROM_DESCRIPTOR_SCALE_DIVISOR;
    if (qnd_mu10_threshold_source_adjust(&source_inputs, &source_result) !=
            QND_MU10_THRESHOLD_SOURCE_OK) {
        return QND_MU10_ROM_VOICE_DATA_THRESHOLD;
    }
    next.signed_key_delta = source_result.signed_delta;
    next.descriptor_index = next.descriptor_plus_11;
    next.lookup_table_offset = QND_MU10_ROM_DESCRIPTOR_SCALE_TABLE_OFFSET;
    next.magnitude = source_result.magnitude;
    next.lookup_scale = source_inputs.lookup_scale;
    next.product = source_result.product;
    next.quotient = source_result.quotient;
    next.remainder = source_result.remainder;
    next.adjusted_threshold = source_result.adjusted_threshold;

    selector_inputs.threshold_606a60 = source_result.adjusted_threshold;
    selector_inputs.context_606a34_plus_08 = inputs->object_plus08;
    selector_inputs.descriptor_plus_0f = next.descriptor_plus_0f;
    selector_inputs.context_606a34_plus_ba = inputs->object_plus_ba;
    selector_inputs.helper_r1 = inputs->helper_r1;
    selector_inputs.global_60336f = inputs->global_60336f;
    selector_inputs.global_60336a = inputs->global_60336a;
    selector_inputs.global_603362 = inputs->global_603362;
    if (mu10_selector_threshold_adjust(&selector_inputs, &selector_threshold) != 0) {
        return QND_MU10_ROM_VOICE_DATA_SELECTOR_THRESHOLD;
    }
    next.selector_threshold = selector_threshold;

    if (mu10_selector_row_select(inputs->control_rom,
            inputs->control_rom_bytes, next.selector_bytes[0],
            next.selector_bytes[1], selector_threshold, &selection) != 0) {
        return QND_MU10_ROM_VOICE_DATA_ROW_SELECTION;
    }
    next.selected_row_address = selection.selected_row_address;
    next.firmware_staging_base = 0x00606A78U;
    next.rows_examined = selection.rows_examined;
    next.row_matched = selection.matched;
    if (selection.matched == 0U) {
        return QND_MU10_ROM_VOICE_DATA_ROW_SELECTION;
    }

    row_offset = (size_t)selection.selected_row_address;
    if (row_offset > inputs->control_rom_bytes ||
        inputs->control_rom_bytes - row_offset < QND_MU10_ROM_VOICE_ROW_BYTES) {
        return QND_MU10_ROM_VOICE_DATA_ROW_BOUNDS;
    }
    memcpy(next.raw_row, inputs->control_rom + row_offset, sizeof(next.raw_row));

    if (mu10_selected_row_stage(next.raw_row, sizeof(next.raw_row), staging,
            sizeof(staging)) != 0) {
        return QND_MU10_ROM_VOICE_DATA_ROW_STAGE;
    }
    for (index = 0U; index < QND_MU10_ROM_STAGE_FIELD_COUNT; ++index) {
        next.stage_fields[index].staging_offset = stage_offsets[index];
        next.stage_fields[index].value = staging[stage_offsets[index]];
    }

    if (qnd_mu10_row_wave_candidate_extract(next.raw_row, sizeof(next.raw_row),
            &wave_candidate) != QND_MU10_ROW_WAVE_CANDIDATE_OK) {
        return QND_MU10_ROM_VOICE_DATA_WAVE_CANDIDATE;
    }
    next.raw_start_bytes[0] = wave_candidate.raw_start_bytes[0];
    next.raw_start_bytes[1] = wave_candidate.raw_start_bytes[1];
    next.raw_loop_bytes[0] = wave_candidate.raw_loop_bytes[0];
    next.raw_loop_bytes[1] = wave_candidate.raw_loop_bytes[1];
    next.candidate_wave_offset = wave_candidate.candidate_offset;
    next.within_wave_image = ((size_t)wave_candidate.candidate_offset < inputs->wave_rom_bytes)
        ? 1U : 0U;
    if (next.within_wave_image != 0U &&
        inputs->wave_rom_bytes - (size_t)wave_candidate.candidate_offset >=
            QND_MU10_ROM_WAVE_PREFIX_BYTES) {
        memcpy(next.wave_prefix,
            inputs->wave_rom + wave_candidate.candidate_offset,
            sizeof(next.wave_prefix));
        next.has_wave_prefix = 1U;
    }

    *result = next;
    return QND_MU10_ROM_VOICE_DATA_OK;
}
