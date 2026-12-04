#ifndef ROMNEZIA_MU10_EXPERIMENTAL_FILTER_H
#define ROMNEZIA_MU10_EXPERIMENTAL_FILTER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mu10_experimental_filter_state {
  int32_t q;
  int32_t b;
  int32_t low;
  uint16_t k;
} mu10_experimental_filter_state;

typedef enum mu10_experimental_filter_status {
  MU10_EXPERIMENTAL_FILTER_OK = 0,
  MU10_EXPERIMENTAL_FILTER_INVALID_ARGUMENT = 1,
  MU10_EXPERIMENTAL_FILTER_UNSUPPORTED_VELOCITY = 2
} mu10_experimental_filter_status;

/* Initializes the pinned MAME-reference Q/K setting observed at velocities
 * 1..127 for keys 48, 60, and 72. The shared table is a software-reference
 * observation, not a physical SWP00 transfer law. */
mu10_experimental_filter_status mu10_experimental_filter_init(
    mu10_experimental_filter_state* state, uint8_t velocity);

/* Initializes the pinned MAME software-reference Q/K word captured for
 * program-68 Oboe key 68 at velocities 1..127, adjusted by a per-key
 * difference observed in offline register traces. Some keys have only the
 * five-velocity grid for that difference. This is not a physical SWP00 law. */
mu10_experimental_filter_status mu10_experimental_filter_init_oboe(
    mu10_experimental_filter_state* state, uint8_t velocity,
    int16_t key_qk_offset);

/* One pinned MAME SWP00 Chamberlin-filter step. Returns the signed 16.6 low
 * state; divide by (32768*64) to convert it to normalized floating PCM. */
int32_t mu10_experimental_filter_step(mu10_experimental_filter_state* state,
                                      int16_t input);

#ifdef __cplusplus
}
#endif

#endif
