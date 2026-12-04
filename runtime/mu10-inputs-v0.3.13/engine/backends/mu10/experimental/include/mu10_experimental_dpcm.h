#ifndef ROMNEZIA_MU10_EXPERIMENTAL_DPCM_H
#define ROMNEZIA_MU10_EXPERIMENTAL_DPCM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mu10_experimental_dpcm_state {
  int32_t previous;
  int32_t current;
  int32_t delta;
} mu10_experimental_dpcm_state;

typedef enum mu10_experimental_dpcm_status {
  MU10_EXPERIMENTAL_DPCM_OK = 0,
  MU10_EXPERIMENTAL_DPCM_INVALID_ARGUMENT = 1,
  MU10_EXPERIMENTAL_DPCM_INSUFFICIENT_CAPACITY = 2,
  MU10_EXPERIMENTAL_DPCM_UNSTABLE_LOOP = 3
} mu10_experimental_dpcm_status;

/* MAME SWP00 software-reference arithmetic. This is not a silicon claim. */
void mu10_experimental_dpcm_reset(mu10_experimental_dpcm_state* state);
mu10_experimental_dpcm_status mu10_experimental_dpcm_step(
    uint8_t format, uint8_t input, mu10_experimental_dpcm_state* state,
    int16_t* previous, int16_t* current);

/* Decode a bounded byte run to immutable PCM. Output requires byte_count+1
 * samples: sample zero is the pre-read zero state, followed by each update. */
mu10_experimental_dpcm_status mu10_experimental_dpcm_decode(
    uint8_t format, const uint8_t* bytes, size_t byte_count,
    int16_t* output, size_t output_capacity);

/* Decode a loop after its first traversal and require the carried MAME-model
 * predictor state to return to its loop-entry state. Output contains exactly
 * loop_count phase samples; failure leaves output untouched. */
mu10_experimental_dpcm_status mu10_experimental_dpcm_decode_steady_loop(
    uint8_t format, const uint8_t* prefix, size_t prefix_count,
    const uint8_t* loop_bytes, size_t loop_count,
    int16_t* output, size_t output_capacity);

#ifdef __cplusplus
}
#endif

#endif
