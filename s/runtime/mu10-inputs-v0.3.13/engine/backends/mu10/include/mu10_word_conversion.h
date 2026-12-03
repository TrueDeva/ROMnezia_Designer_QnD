#ifndef ROMNEZIA_MU10_WORD_CONVERSION_H
#define ROMNEZIA_MU10_WORD_CONVERSION_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { MU10_WORD_TABLE_BYTES = 2402 };
typedef struct mu10_word_result {
    uint16_t packed_word;
    uint16_t shifted_table_word;
    uint16_t table_index;
    uint16_t accumulated_word;
} mu10_word_result;
/* Internal original 61D22/61B5E arithmetic, no public pitch/clock/CCR claim.
 * Caller supplies immutable, validated original BE16 ROM[100..A62) data.
 * ROM/model identity validation belongs to non-realtime preparation, NOT here.
 * Evidence currently covers flags 00/C0; other classes are refused explicitly.
 * Input must be signed16; offsets are words and their sum wraps modulo65536.
 * No allocation, I/O, locks or global mutable state. Invalid calls do not write
 * output. Output must not overlap the table. Return 0 success, -1 invalid.
 */
int mu10_word_convert(const uint8_t *table, size_t table_bytes,
                      int32_t input, uint16_t offset_a, uint16_t offset_b,
                      uint8_t flags, mu10_word_result *output);
#ifdef __cplusplus
}
#endif
#endif
