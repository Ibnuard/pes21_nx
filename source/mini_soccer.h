#ifndef FNX_MINI_SOCCER_H
#define FNX_MINI_SOCCER_H

#include <stdint.h>

/* Deliberately absent from ordinary release builds. */
#ifndef PES_MINI_SOCCER_EXPERIMENT
#define PES_MINI_SOCCER_EXPERIMENT 0
#endif

enum {
  MINI_SOCCER_CAP_PLAYERS = 1u,
  MINI_SOCCER_CAP_PITCH = 2u,
  MINI_SOCCER_CAP_ARENA = 4u,
  MINI_SOCCER_CAP_INTRO = 8u,
  MINI_SOCCER_CAP_SETPIECES = 16u,
  MINI_SOCCER_CAP_PRESENTATION = 32u,
  MINI_SOCCER_CAP_FENCE = 64u,
  MINI_SOCCER_REQUIRED_CAPS = 127u,
  MINI_SOCCER_PLAYERS_PER_SIDE = 6u
};

/* Read by presentation; changed only at native match/menu boundaries. */
int mini_soccer_active(void);
int mini_soccer_available(void);
int mini_soccer_begin(void);
void mini_soccer_end(void);
void mini_soccer_set_capability(uint32_t capability, int available);

/* Formation slots are the squad's plan order, with the actual keeper at zero.
 * Native actors can use a different permutation: the admission adapter maps
 * these slots through member identity before applying its six-player mask. */
static inline int mini_soccer_plan_slot_enabled(uint32_t slot) {
  return slot <= 10u && (slot & 1u) == 0u;
}

#endif
