#ifndef FNX_MINI_SOCCER_GAMEPLAN_H
#define FNX_MINI_SOCCER_GAMEPLAN_H

#include "gameplan_shapes.h"
#include "mini_soccer.h"

/* UI shapes contain seven logical positions. Native SquadData still owns
 * eleven formation slots; the admission bridge maps these by member identity. */
static const uint8_t mini_soccer_plan_slots[MINI_SOCCER_PLAYERS_PER_SIDE] =
    {0, 2, 4, 6, 7, 8, 10};
static const FnxGameplanShape mini_soccer_shapes[] = {
    {"2-3-1", {0,1,1,6,5,7,12},
      {52,28,77,15,52,90,52}, {2,13,13,27,27,27,41}},
    {"3-2-1", {0,1,1,1,5,5,12},
      {52,18,52,87,30,75,52}, {2,13,13,13,28,28,41}},
    {"2-2-2", {0,1,1,5,5,12,12},
      {52,28,77,28,77,32,73}, {2,13,13,27,27,41,41}},
};
#define MINI_SOCCER_SHAPE_COUNT \
    (sizeof(mini_soccer_shapes) / sizeof(mini_soccer_shapes[0]))

/* Real match substitutes stay at the top, followed by the four unused native
 * starter slots and the unregistered reserves. No native identity is erased. */
static inline uint32_t mini_soccer_bench_rank(uint32_t order) {
  return order >= 11u && order < 18u ? order - 11u :
      order < 11u ? order + 7u : order + 18u;
}

/* Appointment bytes contain MemberIds, not formation-slot numbers. Keep valid
 * captain/taker choices; an unused native starter cannot take a mini restart. */
static inline int mini_soccer_normalize_duties(uint8_t settings[52]) {
  uint32_t admitted = 0u;
  for (unsigned i = 0; i < MINI_SOCCER_PLAYERS_PER_SIDE; ++i) {
    const uint32_t member = settings[mini_soccer_plan_slots[i]];
    if (member >= 18u || (admitted & (1u << member))) return 0;
    admitted |= 1u << member;
  }
  int changed = 0;
  for (unsigned i = 40u; i < 50u; ++i) {
    const uint32_t member = settings[i];
    if (member < 18u && (admitted & (1u << member))) continue;
    const uint8_t replacement = i >= 46u && i <= 48u ? 255u : settings[10];
    if (settings[i] != replacement) { settings[i] = replacement; changed = 1; }
  }
  if (settings[50]) { settings[50] = 0; changed = 1; }
  if (settings[51]) { settings[51] = 0; changed = 1; }
  return changed;
}

#endif
