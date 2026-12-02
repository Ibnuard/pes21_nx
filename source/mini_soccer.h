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
  MINI_SOCCER_PLAYERS_PER_SIDE = 7u
};

/* Read by presentation; changed only at native match/menu boundaries. */
int mini_soccer_active(void);
int mini_soccer_available(void);
int mini_soccer_begin(void);
void mini_soccer_end(void);
void mini_soccer_set_capability(uint32_t capability, int available);

/* Game-thread handoff from the owning SquadData to the compact native pitch.
 * Coordinates use Formation's {depth 0..48, width 0..105} convention. */
void mini_soccer_plan_set(uint32_t side, uint32_t tactics, uint32_t slot,
    uint32_t role, uint32_t depth, uint32_t width);
void mini_soccer_plan_select(uint32_t side, uint32_t tactics);
int mini_soccer_plan_get(uint32_t side, uint32_t tactics, uint32_t slot,
    uint32_t *role, float position[3]);

/* Formation slots are the squad's plan order, with the actual keeper at zero.
 * Native actors can use a different permutation: the admission adapter maps
 * these slots through member identity before applying its seven-player mask. */
static inline int mini_soccer_plan_slot_enabled(uint32_t slot) {
  return slot <= 10u && ((slot & 1u) == 0u || slot == 7u);
}

#endif
