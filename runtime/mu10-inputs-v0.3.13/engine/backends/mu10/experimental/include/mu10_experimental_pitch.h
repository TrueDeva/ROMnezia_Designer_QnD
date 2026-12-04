#ifndef ROMNEZIA_MU10_EXPERIMENTAL_PITCH_H
#define ROMNEZIA_MU10_EXPERIMENTAL_PITCH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Reproduce the hash-pinned MAME SWP00 step expression. This is a software
 * reference, not a claim about physical SWP00 silicon. */
uint32_t mu10_mame_swp00_pitch_step_q15(uint16_t pitch_word);

#ifdef __cplusplus
}
#endif

#endif
