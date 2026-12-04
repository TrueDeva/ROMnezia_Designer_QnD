#ifndef MU10_EXPERIMENTAL_LFO_H
#define MU10_EXPERIMENTAL_LFO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mu10_experimental_lfo_state {
  uint32_t counter;
  uint8_t speed;
  uint8_t pitch_depth;
  int32_t latest_pitch_modulation;
} mu10_experimental_lfo_state;

void mu10_experimental_lfo_reset(mu10_experimental_lfo_state *state);
void mu10_experimental_lfo_configure(mu10_experimental_lfo_state *state,
                                     uint8_t speed, uint8_t pitch_depth);
void mu10_experimental_lfo_set_pitch_depth(mu10_experimental_lfo_state *state,
                                           uint8_t pitch_depth);
int32_t mu10_experimental_lfo_step(mu10_experimental_lfo_state *state);
uint8_t mu10_experimental_oboe_pitch_depth(uint8_t controller);

#ifdef __cplusplus
}
#endif

#endif
