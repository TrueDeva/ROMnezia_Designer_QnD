#ifndef ROMNEZIA_MU10_EXPERIMENTAL_ENVELOPE_H
#define ROMNEZIA_MU10_EXPERIMENTAL_ENVELOPE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum mu10_experimental_envelope_mode {
  MU10_EXPERIMENTAL_ENVELOPE_ATTACK = 0,
  MU10_EXPERIMENTAL_ENVELOPE_DECAY = 1,
  MU10_EXPERIMENTAL_ENVELOPE_DONE = 2
} mu10_experimental_envelope_mode;

typedef struct mu10_experimental_envelope_state {
  uint16_t level;
  uint8_t attack_speed;
  uint8_t attack_level;
  uint8_t decay_speed;
  uint8_t decay_level;
  mu10_experimental_envelope_mode mode;
} mu10_experimental_envelope_state;

typedef enum mu10_experimental_envelope_status {
  MU10_EXPERIMENTAL_ENVELOPE_OK = 0,
  MU10_EXPERIMENTAL_ENVELOPE_INVALID_ARGUMENT = 1,
  MU10_EXPERIMENTAL_ENVELOPE_UNSUPPORTED_VELOCITY = 2
} mu10_experimental_envelope_status;

/* Captured program-68 GLO byte for velocities 1..127, key 68. The key offset
 * is the per-key difference found in the five-velocity register grid; keys
 * 36..86 use 0 and keys 87..96 use +4. This is MAME software-reference data. */
mu10_experimental_envelope_status mu10_experimental_oboe_glo(
    uint8_t velocity, int8_t key_offset, uint8_t* glo_register);

/* Initializes the pinned MAME SWP00 envelope block at key-on. */
mu10_experimental_envelope_status mu10_experimental_envelope_init(
    mu10_experimental_envelope_state* state, uint8_t attack_speed,
    uint8_t attack_level, uint8_t decay_speed, uint8_t decay_level);

/* Firmware note-off writes the new decay pair and changes the envelope mode
 * to DECAY. */
void mu10_experimental_envelope_note_off(
    mu10_experimental_envelope_state* state, uint8_t decay_speed,
    uint8_t decay_level);

/* Returns the current 12-bit attenuation then advances one SWP00 sample.
 * sample_counter is the device-clock sample phase used by MAME's interpolation
 * subblock, not the host audio frame index. */
uint16_t mu10_experimental_envelope_step(
    mu10_experimental_envelope_state* state, uint32_t sample_counter);

/* MAME's mixer retires an envelope when it is DONE and attenuation is >= 0x800. */
int mu10_experimental_envelope_active(
    const mu10_experimental_envelope_state* state);

/* Exact pinned MAME SWP00 4.8 attenuation applied to a signed 16.6 sample. */
int32_t mu10_experimental_volume_apply(int32_t attenuation,
                                       int32_t sample_16_6);

#ifdef __cplusplus
}
#endif

#endif
