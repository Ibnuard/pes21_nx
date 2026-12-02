#include "mini_soccer.h"
#include "mini_soccer_gameplan.h"
#include "mini_soccer_geometry.h"

static uint32_t mini_soccer_capabilities;
static uint32_t mini_soccer_selected;
typedef struct { uint8_t role, depth, width, valid; } MiniSoccerPlanPosition;
static MiniSoccerPlanPosition mini_soccer_plans[2][2][11];
static uint32_t mini_soccer_plan_tactics[2];

void mini_soccer_plan_set(uint32_t side, uint32_t tactics, uint32_t slot,
    uint32_t role, uint32_t depth, uint32_t width) {
  if (side > 1u || tactics > 1u || !mini_soccer_plan_slot_enabled(slot) ||
      role > 12u || depth > 48u || width > 105u) return;
  mini_soccer_plans[side][tactics][slot] =
      (MiniSoccerPlanPosition){role, depth, width, 1};
}

void mini_soccer_plan_select(uint32_t side, uint32_t tactics) {
  if (side < 2u && tactics < 2u) mini_soccer_plan_tactics[side] = tactics;
}

int mini_soccer_plan_get(uint32_t side, uint32_t tactics, uint32_t slot,
    uint32_t *role, float position[3]) {
  if (!mini_soccer_active() || side > 1u || tactics > 2u ||
      !mini_soccer_plan_slot_enabled(slot)) return 0;
  if (tactics == 2u) tactics = mini_soccer_plan_tactics[side];
  MiniSoccerPlanPosition p = mini_soccer_plans[side][tactics][slot];
  if (!p.valid) {
    for (unsigned i = 0; i < MINI_SOCCER_PLAYERS_PER_SIDE; ++i)
      if (mini_soccer_plan_slots[i] == slot)
        p = (MiniSoccerPlanPosition){mini_soccer_shapes[0].role[i],
            mini_soccer_shapes[0].y[i], mini_soccer_shapes[0].x[i], 1};
  }
  if (role) *role = p.role;
  if (position) {
    position[0] = ((float)p.depth / 24.0f - 1.0f) * MINI_SOCCER_HALF_LENGTH_M * 0.92f;
    position[1] = 0.0f;
    position[2] = (((float)p.width - 52.0f) / (p.width <= 52u ? 52.0f : 53.0f)) * MINI_SOCCER_HALF_WIDTH_M * 0.85f;
  }
  return 1;
}

int mini_soccer_active(void) {
  return PES_MINI_SOCCER_EXPERIMENT &&
      __atomic_load_n(&mini_soccer_selected, __ATOMIC_ACQUIRE) != 0u;
}

int mini_soccer_available(void) {
  return PES_MINI_SOCCER_EXPERIMENT &&
      (__atomic_load_n(&mini_soccer_capabilities, __ATOMIC_ACQUIRE) &
       MINI_SOCCER_REQUIRED_CAPS) == MINI_SOCCER_REQUIRED_CAPS;
}

int mini_soccer_begin(void) {
  const int ready = mini_soccer_available();
  for (unsigned side = 0; side < 2u; ++side) {
    mini_soccer_plan_tactics[side] = 0u;
    for (unsigned tactic = 0; tactic < 2u; ++tactic)
      for (unsigned slot = 0; slot < 11u; ++slot)
        mini_soccer_plans[side][tactic][slot].valid = 0u;
  }
  __atomic_store_n(&mini_soccer_selected, ready ? 1u : 0u, __ATOMIC_RELEASE);
  return ready;
}

void mini_soccer_end(void) {
  __atomic_store_n(&mini_soccer_selected, 0u, __ATOMIC_RELEASE);
}

void mini_soccer_set_capability(uint32_t capability, int available) {
  capability &= MINI_SOCCER_REQUIRED_CAPS;
  if (available)
    __atomic_fetch_or(&mini_soccer_capabilities, capability, __ATOMIC_RELEASE);
  else {
    __atomic_fetch_and(&mini_soccer_capabilities, ~capability, __ATOMIC_RELEASE);
    mini_soccer_end();
  }
}
