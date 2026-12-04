#include "mu10_word_conversion.h"

int mu10_word_convert(const uint8_t *table, size_t table_bytes,
                      int32_t input, uint16_t offset_a, uint16_t offset_b,
                      uint8_t flags, mu10_word_result *output)
{
    uint32_t word, magnitude, remainder, index, value;
    int32_t effective, q;
    mu10_word_result result;
    if (table == NULL || output == NULL || table_bytes != MU10_WORD_TABLE_BYTES
        || input < -32768 || input > 32767 || (flags != 0 && flags != 0xc0))
        return -1;
    /* Conversion to unsigned is defined modulo2^32, then explicitly mask. */
    word = ((uint32_t)input + offset_a + offset_b) & UINT32_C(65535);
    effective = word >= 32768 ? (int32_t)word - 65536 : (int32_t)word;
    magnitude = (uint32_t)(effective < 0 ? -effective : effective);
    remainder = magnitude % 1200;
    if (effective >= 0) {
        q = (int32_t)(magnitude / 1200) + 1;
        index = 1200 - remainder;
    } else {
        q = -(int32_t)(magnitude / 1200);
        index = remainder;
    }
    value = ((uint32_t)table[2 * index] << 8) | table[2 * index + 1];
    if (q < -8) {
        do { value >>= 1; ++q; } while (q < -8);
    } else if (flags == 0xc0) {
        if (q >= 4) q = 3;
    } else if (q > 8) {
        q = 7;
    }
    result.packed_word = (uint16_t)((((uint32_t)q & 15) << 12) | value);
    result.shifted_table_word = (uint16_t)value;
    result.table_index = (uint16_t)index;
    result.accumulated_word = (uint16_t)word;
    *output = result;
    return 0;
}
