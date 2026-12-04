#ifndef QND_MU10_ROM_VOICE_DATA_CANDIDATE_H
#define QND_MU10_ROM_VOICE_DATA_CANDIDATE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    QND_MU10_ROM_DESCRIPTOR_MIN_BYTES = 0x13,
    QND_MU10_ROM_DESCRIPTOR_INDEX_OFFSET = 0x11,
    QND_MU10_ROM_DESCRIPTOR_THRESHOLD_OFFSET = 0x12,
    QND_MU10_ROM_DESCRIPTOR_SELECTOR_OFFSET = 0x00,
    QND_MU10_ROM_DESCRIPTOR_SCALE_TABLE_OFFSET = 0x0C62,
    QND_MU10_ROM_DESCRIPTOR_SCALE_DIVISOR = 100,
    QND_MU10_ROM_VOICE_ROW_BYTES = 16,
    QND_MU10_ROM_WAVE_PREFIX_BYTES = 16,
    QND_MU10_ROM_STAGE_BYTES = 32,
    QND_MU10_ROM_STAGE_FIELD_COUNT = 8
};

typedef struct qnd_mu10_rom_voice_data_inputs {
    const uint8_t *control_rom;
    size_t control_rom_bytes;
    const uint8_t *wave_rom;
    size_t wave_rom_bytes;
    uint32_t descriptor_rom_offset;
    uint8_t event_key;
    uint8_t object_plus08;
    uint8_t object_plus_ba;
    uint16_t helper_r1;
    uint8_t global_60336f;
    uint8_t global_60336a;
    uint8_t global_603362;
} qnd_mu10_rom_voice_data_inputs;

typedef struct qnd_mu10_rom_stage_field {
    uint8_t staging_offset;
    uint8_t value;
} qnd_mu10_rom_stage_field;

typedef struct qnd_mu10_rom_voice_data_result {
    uint32_t descriptor_rom_offset;
    uint8_t selector_bytes[2];
    uint8_t descriptor_plus_0f;
    uint8_t descriptor_plus_11;
    uint8_t descriptor_plus_12;
    uint8_t descriptor_index;
    uint32_t lookup_table_offset;
    int16_t signed_key_delta;
    uint8_t magnitude;
    uint8_t lookup_scale;
    uint16_t product;
    uint8_t quotient;
    uint16_t remainder;
    uint8_t adjusted_threshold;
    uint8_t selector_threshold;
    uint32_t selected_row_address;
    uint32_t firmware_staging_base;
    uint32_t rows_examined;
    uint8_t row_matched;
    uint8_t raw_row[QND_MU10_ROM_VOICE_ROW_BYTES];
    qnd_mu10_rom_stage_field stage_fields[QND_MU10_ROM_STAGE_FIELD_COUNT];
    uint8_t raw_start_bytes[2];
    uint8_t raw_loop_bytes[2];
    uint32_t candidate_wave_offset;
    uint8_t within_wave_image;
    uint8_t has_wave_prefix;
    uint8_t wave_prefix[QND_MU10_ROM_WAVE_PREFIX_BYTES];
} qnd_mu10_rom_voice_data_result;

enum {
    QND_MU10_ROM_VOICE_DATA_OK = 0,
    QND_MU10_ROM_VOICE_DATA_NULL = 1,
    QND_MU10_ROM_VOICE_DATA_OVERLAP = 2,
    QND_MU10_ROM_VOICE_DATA_DESCRIPTOR_BOUNDS = 3,
    QND_MU10_ROM_VOICE_DATA_UNSUPPORTED_DESCRIPTOR_INDEX = 4,
    QND_MU10_ROM_VOICE_DATA_THRESHOLD = 5,
    QND_MU10_ROM_VOICE_DATA_SELECTOR_THRESHOLD = 6,
    QND_MU10_ROM_VOICE_DATA_ROW_SELECTION = 7,
    QND_MU10_ROM_VOICE_DATA_ROW_BOUNDS = 8,
    QND_MU10_ROM_VOICE_DATA_ROW_STAGE = 9,
    QND_MU10_ROM_VOICE_DATA_WAVE_CANDIDATE = 10
};

/* Bounded native C11 composition of the hash-pinned descriptor-index-0
   threshold, selector-row, row-stage and raw wave-byte evidence. Inputs are
   caller-owned ROM views plus explicit captured state; this does not infer a
   MIDI-to-descriptor path, sample format/address units, chip behavior, or an
   audio capability. Unqualified arithmetic and all errors leave result
   unchanged. The result must not overlap the input structure or either input
   ROM view. */
int qnd_mu10_rom_voice_data_candidate(
    const qnd_mu10_rom_voice_data_inputs *inputs,
    qnd_mu10_rom_voice_data_result *result);

#ifdef __cplusplus
}
#endif

#endif
