/* Local COM ownership, native copied-team admission, and primary pressure.
 * Native actions still own movement, collision, tackling and difficulty.
 * Include before native_pad_lab.inc, after the exhibition settings state. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#ifndef COM_DEFENCE_LOCAL_ARMED
#define COM_DEFENCE_LOCAL_ARMED() \
  (__atomic_load_n(&exhibition_match_settings_armed, __ATOMIC_ACQUIRE) != 0u)
#endif
#ifndef COM_DEFENCE_CONFIGURED_LEVEL
#define COM_DEFENCE_CONFIGURED_LEVEL() \
  __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE)
#endif

static void (*com_defence_change_cpu)(void *, int);
static void *(*com_defence_registry)(void);
static void (*com_defence_command_original)(void *, void *, const void *, int);
static void (*com_defence_level_original)(void *, uint32_t, uint32_t);
static void (*com_defence_cost_original)(void *, int);
static void *com_defence_team_ai[2];
static uint32_t com_defence_installed;
static uint32_t com_defence_report_count;
/* Detailed diagnostics open the SD journal. Keep those out of live play in
 * production. The overlay samples the aggregate counters at a break. */
#ifdef PERF_TRACE
#define COM_VERBOSE 1
#else
#define COM_VERBOSE 0
#endif
static void *(*com_defence_get_team_ai)(const void *, uint32_t);
static uint32_t (*com_defence_get_cursor)(const void *, uint32_t);
static void (*com_defence_player_main_original)(void *, void *);
static uint32_t (*com_defence_action_original)(void *, uint32_t *,
    const void *, void *, const void *, void *);
/* Native GetDelayPoint returns a 29-byte value with 4-byte alignment, rounded
 * to 32 bytes. AAPCS64 therefore passes its result address in x8. */
typedef struct { uint32_t words[8]; } com_defence_delay_result;
static com_defence_delay_result (*com_defence_delay_original)(
    const void *, uint32_t, uint32_t, uint32_t, float);
static uintptr_t com_defence_delay_callers[2];
static uint32_t com_defence_admission_reports;
static uint32_t com_defence_distance_reports;
static uint32_t com_defence_previous_observation;
static void (*com_defence_cover_original)(void *, const void *, void *);
static const void *(*com_defence_constant_original)(const void *, uint32_t);
static uintptr_t com_defence_cover_caller;
static uint32_t com_defence_cover_reports;
/* Native DefenceCover is 0x90 bytes, including its vptr. Each synchronous
 * Update owns its copy; no shared parameter or human team's data is changed. */
typedef struct { uint64_t words[18]; } com_defence_cover_copy;
static __thread com_defence_cover_copy *com_defence_cover_scope;
static void (*com_defence_team_original)(void *, const void *, void *, int);
static int (*com_defence_convert_original)(const void *, const uint32_t *);
static const void *(*com_defence_get_move)(const void *, uint32_t);
static uint32_t (*com_defence_get_carrier)(const void *, int);
static const float *(*com_defence_get_ball_position)(const void *);
static void (*com_defence_set_action)(void *, uint32_t, uint32_t);
static uint32_t com_defence_pressure_player = UINT32_MAX;
static uint32_t com_defence_pressure_carrier = UINT32_MAX;
/* One atomic carrier/actor pair, validated against the published native action. */
static uint32_t com_defence_support = UINT32_MAX;
static uint32_t com_defence_support_reports;
static uint32_t com_defence_pressure_reports;
static uint32_t com_defence_selection_ticks, com_defence_unmarked_ticks;
static uint32_t com_defence_selected_ticks, com_defence_command_ticks;
static uint32_t com_defence_press_ticks, com_defence_chain_reports;
static void (*com_defence_matchup_original)(void *, const void *, void *);
static void (*com_defence_clear_action)(void *, uint32_t);
static uint32_t (*com_defence_matchup_action_original)(const void *, const void *);
/* Native Vector3 is a three-float HFA returned in s0/s1/s2. */
typedef struct { float x, y, z; } com_defence_vector;
static com_defence_vector (*com_defence_get_goal)(const void *, uint32_t);
static void (*com_defence_set_mark)(void *, uint32_t, uint32_t);
static void (*com_defence_marks_original)(void *, const void *, void *, uint32_t, uint32_t);
static int (*com_defence_instruction_original)(const void *, uint32_t, uint32_t, uint32_t);
static uintptr_t com_defence_marks_caller, com_defence_hard_callers[4];
static __thread void *com_defence_mark_team;
static __thread uint32_t com_defence_mark_scope;
static __thread const uint32_t *com_defence_mark_scope_actors;
static uint32_t com_defence_mark_targets, com_defence_mark_carrier = UINT32_MAX;
static uint32_t com_defence_mark_actors[11];
static uint32_t com_defence_mark_reports;

static int com_defence_report_available(void) {
  return __atomic_fetch_add(&com_defence_report_count, 1u, __ATOMIC_RELAXED) < 8u;
}

static uint32_t com_defence_u32(const void *p, size_t offset) {
  uint32_t value;
  memcpy(&value, (const uint8_t *)p + offset, sizeof(value));
  return value;
}
static void *com_defence_pointer(const void *p, size_t offset) {
  void *value;
  memcpy(&value, (const uint8_t *)p + offset, sizeof(value));
  return value;
}
static int com_defence_local_single_player(void) {
  return com_defence_installed && COM_DEFENCE_LOCAL_ARMED() &&
      pes_controller_native_pad_lab_active() &&
      !pes_controller_native_pad_lab_two_player();
}

/* Called before each local bootstrap, including rematch. Never retain an AI
 * object's address as proof of ownership across fixture generations. */
static void com_defence_prepare_match(void) {
  __atomic_store_n(&com_defence_team_ai[0], NULL, __ATOMIC_RELEASE);
  __atomic_store_n(&com_defence_team_ai[1], NULL, __ATOMIC_RELEASE);
  __atomic_store_n(&com_defence_report_count, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_admission_reports, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_distance_reports, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_previous_observation, UINT32_MAX, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_cover_reports, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_pressure_player, UINT32_MAX, __ATOMIC_RELEASE);
  __atomic_store_n(&com_defence_pressure_carrier, UINT32_MAX, __ATOMIC_RELEASE);
  __atomic_store_n(&com_defence_support, UINT32_MAX, __ATOMIC_RELEASE);
  __atomic_store_n(&com_defence_support_reports, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_pressure_reports, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_selection_ticks, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_unmarked_ticks, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_selected_ticks, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_command_ticks, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_press_ticks, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_chain_reports, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&com_defence_mark_targets, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&com_defence_mark_carrier, UINT32_MAX, __ATOMIC_RELEASE);
  __atomic_store_n(&com_defence_mark_reports, 0u, __ATOMIC_RELAXED);
  for (unsigned i = 0; i < 11u; ++i)
    __atomic_store_n(&com_defence_mark_actors[i], UINT32_MAX, __ATOMIC_RELEASE);
}

static int com_defence_repair_cursor(void *cursor) {
  if (!cursor || !com_defence_local_single_player() ||
      !com_defence_change_cpu || ((const uint8_t *)cursor)[0] != 2u) return 0;
  /* ChangeCpu(true) also retires the personal input ID. Merely setting pad=-1
   * and CPU=1 still allows CommandPlayer::SetCursorPlayer when ID < 32. */
  if (((const uint8_t *)cursor)[0x0du] &&
      com_defence_u32(cursor, 0x10u) == UINT32_MAX &&
      com_defence_u32(cursor, 0x18u) >= 32u) return 0;
  com_defence_change_cpu(cursor, 1);
  return 1;
}

static void com_defence_cursor_info_ready(void *info) {
  if (!info || !com_defence_local_single_player()) return;
  uint32_t corrected = 0;
  for (uint32_t slot = 0; slot < 24u; ++slot)
    corrected += (uint32_t)com_defence_repair_cursor((uint8_t *)info + slot * 0xa0u);
  if (COM_VERBOSE && corrected && com_defence_report_available()) {
    char text[128];
    snprintf(text, sizeof(text), "Finalized %u COM cursors with native CPU ownership", corrected);
    scene_runtime_note("COM defence", text);
  }
}

static void com_defence_command(void *self, void *commands,
    const void *input, int enabled) {
  if (input && com_defence_local_single_player() && com_defence_registry) {
    const uint32_t slot = com_defence_u32(input, 0x28u);
    const void *registry = com_defence_registry();
    void *info = registry ? com_defence_pointer(registry, 0x310u) : NULL;
    if (info && slot < 24u)
      com_defence_repair_cursor((uint8_t *)info + slot * 0xa0u);
  }
  /* The original native routine decides coach, spectator, invalid player,
   * goalkeeper, and restart behavior after the ownership boundary is valid. */
  com_defence_command_original(self, commands, input, enabled);
}

static void com_defence_level(void *self, uint32_t value, uint32_t side) {
  com_defence_level_original(self, value, side);
  if (!com_defence_local_single_player()) {
    __atomic_store_n(&com_defence_team_ai[0], NULL, __ATOMIC_RELEASE);
    __atomic_store_n(&com_defence_team_ai[1], NULL, __ATOMIC_RELEASE);
    return;
  }
  if (side < 2u) {
    __atomic_store_n(&com_defence_team_ai[side], self, __ATOMIC_RELEASE);
    /* Preserve both observations when they alias. The cost guard then rejects
     * the ambiguous object regardless of which team's setter ran last. */
  }
}

static void com_defence_cost(void *self, int requested) {
  const int cpu = self && com_defence_local_single_player() &&
      self == __atomic_load_n(&com_defence_team_ai[1], __ATOMIC_ACQUIRE) &&
      self != __atomic_load_n(&com_defence_team_ai[0], __ATOMIC_ACQUIRE);
  /* These local modes borrow MyClub's match flow, but have no squad-budget
   * contract. A carried cost-over bit otherwise forces effective ComLevel=0.
   * Only the CPU object identified by native SetComLevel(HomeAway::Away) is
   * eligible. Human, unbound, unarmed and two-player objects are untouched. */
  com_defence_cost_original(self, cpu ? 0 : requested);
  if (cpu && com_defence_report_available()) {
    const uint32_t stored = com_defence_u32(self, 0xa294u);
    const uint32_t penalty = ((const uint8_t *)self)[0xa29cu] != 0;
    char text[180];
    snprintf(text, sizeof(text),
        "configured=%u stored=%u effective=%u cost_requested=%u cost_applied=%u",
        (unsigned)COM_DEFENCE_CONFIGURED_LEVEL(), stored,
        penalty ? 0u : stored, (unsigned)requested & 1u, penalty);
    scene_runtime_note("COM difficulty", text);
  }
}

typedef struct {
  const void *global;
  void *read[2], *write[2];
} com_defence_team_views;

/* TeamAIInfo is Registry::Copy (type 1), not one shared object. SetComLevel
 * observes WriteLock's payload; GlobalRegistry exposes ReadLock's payload.
 * Resolve both through the CURRENT reference's owner block. Comparing the
 * two payload addresses, as v137 did, rejects every ordinary copied team.
 * Saved addresses are compared only: never dereference a retired binding. */
static int com_defence_views(com_defence_team_views *views) {
  if (!com_defence_local_single_player() || !com_defence_registry ||
      !com_defence_get_team_ai) return 0;
  views->global = com_defence_registry();
  if (!views->global) return 0;
  for (uint32_t side = 0; side < 2u; ++side) {
    const void *owner = com_defence_pointer(views->global, 0x2a70u + side * 0x50u);
    void *bound = __atomic_load_n(&com_defence_team_ai[side], __ATOMIC_ACQUIRE);
    if (!owner || !bound || com_defence_u32(owner, 0u) != 1u) return 0;
    views->read[side] = com_defence_pointer(owner, 8u);
    views->write[side] = com_defence_pointer(owner, 0x18u);
    if (!views->read[side] || !views->write[side] ||
        views->read[side] == views->write[side] ||
        views->write[side] != bound ||
        views->read[side] != com_defence_get_team_ai(views->global, side)) return 0;
  }
  return views->read[0] != views->read[1] &&
      views->write[0] != views->write[1] &&
      views->read[0] != views->write[1] && views->read[1] != views->write[0];
}

/* Local career/cup adapters place the user's team on native HOME. Player
 * consumers must inspect the read payload; team updates own the write one. */
static void *com_defence_live_defender(uint32_t player, void **cursor_out) {
  if (cursor_out) *cursor_out = NULL;
  if (player < 11u || player >= 22u || !com_defence_local_single_player() ||
      !com_defence_registry || !com_defence_get_team_ai || !com_defence_get_cursor)
    return NULL;
  com_defence_team_views views;
  if (!com_defence_views(&views)) return NULL;
  const void *global = views.global;
  void *away = views.read[1];
  const void *match = com_defence_pointer(global, 0x4f0u);
  /* Exact open play, not the broader IsInplayMoveSituation predicate which
   * also accepts one restart sub-state. Keep every set piece unchanged. */
  if (!match || com_defence_u32(match, 0x116cu) != 1u ||
      ((const uint8_t *)away)[0x255u] != 0u ||
      ((const uint8_t *)away)[0x4c00u + (player - 11u) * 4u] == 0u)
    return NULL;
  void *info = com_defence_pointer(global, 0x310u);
  if (!info) return NULL;
  uint32_t slot = com_defence_get_cursor(info, player);
  if (slot < 24u) {
    void *cursor = (uint8_t *)info + slot * 0xa0u;
    /* A coach/foreign-side observation is not repairable player ownership. */
    if (((const uint8_t *)cursor)[0] != 2u ||
        ((const uint8_t *)cursor)[6] != 0u ||
        com_defence_u32(cursor, 0x20u) != player) return NULL;
    if (cursor_out) *cursor_out = cursor;
  }
  return away;
}

static void com_defence_player_main(void *player, void *info) {
  void *cursor = NULL;
  if (player && com_defence_live_defender(com_defence_u32(player, 0x18u), &cursor)) {
    if (com_defence_repair_cursor(cursor) && COM_VERBOSE && com_defence_report_available())
      scene_runtime_note("COM defence", "Repaired selected COM before native Player::Main input admission");
  }
  com_defence_player_main_original(player, info);
}

static uint32_t com_defence_action(void *self, uint32_t *cursor_no,
    const void *input, void *output, const void *pad, void *info) {
  void *cursor = NULL;
  const uint32_t player = input ? com_defence_u32(input, 4u) : UINT32_MAX;
  void *away = COM_VERBOSE ? com_defence_live_defender(player, &cursor) : NULL;
  const uint32_t result = com_defence_action_original(self, cursor_no, input,
      output, pad, info);
  /* A native CPU indicator does not require a CursorData record. Logging
   * only actors with one hid the ordinary COM decision path on hardware. */
  if (away && (cursor ||
      player == __atomic_load_n(&com_defence_pressure_player, __ATOMIC_ACQUIRE))) {
    const uint32_t stored = com_defence_u32(away, 0xa294u);
    const uint32_t effective = ((const uint8_t *)away)[0xa29cu] ? 0u : stored;
    const uint32_t cpu = !cursor || ((const uint8_t *)cursor)[0xdu] != 0u;
    const uint32_t signature = ((result & 0xffffu) << 8) | (player << 2) |
        (pad != NULL ? 2u : 0u) | cpu;
    const uint32_t previous = __atomic_exchange_n(&com_defence_previous_observation,
        signature, __ATOMIC_RELAXED);
    if (signature != previous &&
        __atomic_fetch_add(&com_defence_admission_reports, 1u, __ATOMIC_RELAXED) < 12u) {
      char text[180];
      snprintf(text, sizeof(text),
          "presser=%u cpu=%u cursor=%u pad=%u action=%u configured=%u effective=%u",
          player, cpu, cursor != NULL, pad != NULL, result,
          (unsigned)COM_DEFENCE_CONFIGURED_LEVEL(), effective);
      scene_runtime_note("COM admission", text);
    }
  }
  return result;
}

static float com_defence_delay_distance(uintptr_t caller, uint32_t player,
    uint32_t cut, float distance) {
  if (!caller || (caller != com_defence_delay_callers[0] &&
                 caller != com_defence_delay_callers[1]) ||
      (cut != 2u && cut != 3u) || !(distance >= 0.5f && distance <= 32.0f))
    return distance;
  void *cursor = NULL;
  void *away = com_defence_live_defender(player, &cursor);
  if (!away || (cursor && !((const uint8_t *)cursor)[0xdu]) ||
      com_defence_u32(away, 0xa294u) > 600u ||
      ((const uint8_t *)away)[0xa29cu]) return distance;
  /* FL26's pressDist and pressContinueDist are both half Mobile. Its raw
   * CpuLevel rows actually add Legend delay, so they are deliberately not
   * copied. Scale the already-calculated native cushion, keeping every level
   * curve, cut direction, surround override, target and geometry constraint. */
  if (COM_VERBOSE && __atomic_fetch_add(&com_defence_distance_reports, 1u, __ATOMIC_RELAXED) < 2u) {
    char text[120];
    snprintf(text, sizeof(text), "FL26 distance trial player=%u cut=%u level=%u ratio=0.5",
        player, cut, com_defence_u32(away, 0xa294u));
    scene_runtime_note("COM defence", text);
  }
  return distance * 0.5f;
}

static __attribute__((noinline)) com_defence_delay_result com_defence_delay_point(
    const void *registry, uint32_t player, uint32_t target, uint32_t cut, float distance) {
  const uintptr_t caller = (uintptr_t)__builtin_return_address(0);
  return com_defence_delay_original(registry, player, target, cut,
      com_defence_delay_distance(caller, player, cut, distance));
}

static int com_defence_cpu_team(const void *team, int writable) {
  com_defence_team_views views;
  if (!team || !com_defence_views(&views) ||
      (team != views.write[1] && (writable || team != views.read[1]))) return 0;
  const void *match = com_defence_pointer(views.global, 0x4f0u);
  return match && com_defence_u32(match, 0x116cu) == 1u &&
      !((const uint8_t *)team)[0x255u] &&
      com_defence_u32(team, 0xa294u) <= 600u &&
      !((const uint8_t *)team)[0xa29cu];
}

static int com_defence_cover_team(const void *team) {
  return com_defence_cpu_team(team, 1);
}

static const void *com_defence_cover_data(uintptr_t caller, uint32_t kind,
    const void *original) {
  if (!original || !com_defence_cover_scope || !caller ||
      caller != com_defence_cover_caller || kind != 0xbau) return original;
  float minimum;
  memcpy(&minimum, (const uint8_t *)original + 0x88u, sizeof(minimum));
  /* These exact named-record values and their native consumer were checked
   * against the owned FL26 and Mobile loaders. Leave other tuning intact. */
  if (minimum != 5.0f) return original;
  memcpy(com_defence_cover_scope, original, sizeof(*com_defence_cover_scope));
  minimum = 2.0f;
  memcpy((uint8_t *)com_defence_cover_scope + 0x88u, &minimum, sizeof(minimum));
  if (COM_VERBOSE && __atomic_fetch_add(&com_defence_cover_reports, 1u, __ATOMIC_RELAXED) < 1u)
    scene_runtime_note("COM defence", "FL26 cover minimum 5m -> 2m; native geometry retained");
  return com_defence_cover_scope;
}

static __attribute__((noinline)) const void *com_defence_constant(
    const void *self, uint32_t kind) {
  const uintptr_t caller = (uintptr_t)__builtin_return_address(0);
  const void *original = com_defence_constant_original(self, kind);
  return com_defence_cover_data(caller, kind, original);
}

static void com_defence_cover(void *self, const void *input, void *team) {
  com_defence_cover_copy copy;
  com_defence_cover_copy *previous = com_defence_cover_scope;
  com_defence_cover_scope = com_defence_cover_team(team) ? &copy : NULL;
  com_defence_cover_original(self, input, team);
  com_defence_cover_scope = previous;
}

static float com_defence_f32(const void *p, size_t offset) {
  float value;
  memcpy(&value, (const uint8_t *)p + offset, sizeof(value));
  return value;
}

static int com_defence_position(const void *move, float *x, float *z) {
  if (!move) return 0;
  *x = com_defence_f32(move, 0x55cu);
  *z = com_defence_f32(move, 0x564u);
  return isfinite(*x) && isfinite(*z) && fabsf(*x) <= 128.0f && fabsf(*z) <= 128.0f;
}

/* These radii are project tuning, not claimed PC executable constants. Keep
 * the selected difficulty meaningful, without changing any player ability. */
static float com_defence_pressure_radius(uint32_t level) {
  const float closing = level > 400u ? (float)(level - 400u) * 0.025f : 0.0f;
  return 3.0f + (float)level * (11.0f / 600.0f) + closing;
}

static int com_defence_pressure_target(const void *registry, void *team,
    uint32_t *carrier_out, float *x, float *z) {
  if (!registry || !com_defence_cpu_team(team, 0) || !com_defence_get_carrier ||
      !com_defence_get_move || !com_defence_get_ball_position) return 0;
  const uint32_t carrier = com_defence_get_carrier(registry, 0);
  if (carrier >= 11u) return 0;
  const void *global = com_defence_registry();
  const void *match = com_defence_pointer(global, 0x4f0u);
  if (!((const uint8_t *)match)[0x1708u + carrier] ||
      !com_defence_position(com_defence_get_move(global, carrier), x, z)) return 0;
  const void *ball_info = com_defence_pointer(global, 0x90u);
  const float *ball = ball_info ? com_defence_get_ball_position(ball_info) : NULL;
  if (!ball || !isfinite(ball[0]) || !isfinite(ball[1]) || !isfinite(ball[2]) ||
      ball[1] < -0.5f || ball[1] > 1.8f) return 0;
  const float dx = ball[0] - *x, dz = ball[2] - *z;
  /* GetKeepPlayerNo(0) can predict an owner during loose play. Require the
   * ball at that carrier too; never turn a cross or long pass into a chase. */
  if (dx * dx + dz * dz > 9.0f) return 0;
  *carrier_out = carrier;
  return 1;
}

static int com_defence_pressure_actor(void *team, uint32_t player, float *x, float *z) {
  const void *global = com_defence_registry();
  const void *match = com_defence_pointer(global, 0x4f0u);
  if (!match || player < 11u || player >= 22u ||
      !((const uint8_t *)match)[0x1708u + player]) return 0;
  void *cursor = NULL;
  if (!com_defence_live_defender(player, &cursor) ||
      (cursor && !((const uint8_t *)cursor)[0xdu])) return 0;
  if (((const uint8_t *)team)[0x4c00u + (player - 11u) * 4u] == 0u) return 0;
  const uint32_t action = com_defence_u32(team, 0xa2a0u + (player - 11u) * 4u);
  /* Ordinary unassigned/base/cover/mark actors can take over a matchup too.
   * Never steal sliding(48), tackle(49), Sand(53), goal cover(60), pass cut(61)
   * or other special roles. Native player animation admission still runs. */
  if (action != 0u && action != 1u && action != 50u && action != 51u &&
      action != 52u && action != 54u && action != 55u && action != 58u) return 0;
  return com_defence_position(com_defence_get_move(global, player), x, z);
}

static int com_defence_pressure_candidate(void *team, uint32_t player,
    float x, float z, float *distance) {
  float px, pz;
  if (!com_defence_pressure_actor(team, player, &px, &pz)) return 0;
  const float dx = px - x, dz = pz - z;
  *distance = dx * dx + dz * dz;
  return 1;
}

static void com_defence_primary(void *team, uint32_t best) {
  /* The real CPU indicator selects action58, not action52. Retain native
   * Matchup here; the player command builder later chooses Press/tackle.
   * Use the full native clear/set methods to keep both ActionInfo records
   * coherent. +0x78 belongs to loose-ball Follow and must remain untouched. */
  for (uint32_t order = 0; order < 11u; ++order)
    if (order != best - 11u && com_defence_u32(team, 0xa2a0u + order * 4u) == 58u)
      com_defence_clear_action(team, order);
  memcpy((uint8_t *)team + 0x7cu, &best, sizeof(best));
  com_defence_set_action(team, best - 11u, 58u);
}

static uint32_t com_defence_pressure_pick(const void *registry, void *team,
    uint32_t *carrier_out) {
  const uint32_t previous = __atomic_load_n(&com_defence_pressure_player, __ATOMIC_ACQUIRE);
  const uint32_t previous_carrier = __atomic_load_n(&com_defence_pressure_carrier, __ATOMIC_ACQUIRE);
  float x, z;
  uint32_t carrier;
  if (!com_defence_pressure_target(registry, team, &carrier, &x, &z) ||
      !com_defence_set_action || !com_defence_clear_action) return UINT32_MAX;
  float best_distance = INFINITY;
  uint32_t best = UINT32_MAX;
  for (uint32_t player = 11u; player < 22u; ++player) {
    float distance;
    if (com_defence_pressure_candidate(team, player, x, z, &distance) &&
        distance < best_distance) {
      best_distance = distance;
      best = player;
    }
  }
  /* A small hysteresis avoids switching two equally close defenders every
   * frame; a clearly closer teammate still takes over immediately. */
  float distance;
  if (carrier == previous_carrier &&
      com_defence_pressure_candidate(team, previous, x, z, &distance) &&
      distance <= best_distance + 0.36f) best = previous;
  *carrier_out = carrier;
  return best;
}

static int com_defence_mark_action(uint32_t action) {
  /* Delay/Press, Sand, tackles, interceptions, wall and keeper duties belong
   * to their native actors. MarkHard must not recruit those supporting roles. */
  return action == 0u || action == 1u || action == 50u || action == 54u || action == 55u;
}

static int com_defence_mark_context(const void *registry, void *team,
    uint32_t *carrier, float *x, float *z) {
  return com_defence_pressure_target(registry, team, carrier, x, z);
}

/* Project nomination policy; native MARK_HARD owns approach, cover blending,
 * memory, movement and recovery. No player or destination coordinates are
 * written here. The original final UpdateMarkPos must run AFTER nominations. */
static uint32_t com_defence_mark_plan(const void *input, void *team, uint32_t *owner,
    uint32_t actors[11]) {
  com_defence_team_views views;
  const void *registry = input ? com_defence_pointer(input, 0u) : NULL;
  float bx, bz;
  if (!input || com_defence_u32(input, 0x10u) != 1u || !com_defence_views(&views) ||
      team != views.write[1] || !com_defence_get_goal || !com_defence_set_mark ||
      !com_defence_set_action || !com_defence_mark_context(registry, team, owner, &bx, &bz)) return 0u;
  // The carrier can face a native Delay/Follow, or no primary at all. The
  // off-ball defence must still track passing options in those frames.
  const uint32_t primary = com_defence_u32(team, 0x7cu);
  const uint32_t follow = com_defence_u32(team, 0x78u);
  const uint32_t read_primary = com_defence_u32(views.read[1], 0x7cu);
  const uint32_t read_follow = com_defence_u32(views.read[1], 0x78u);
  const com_defence_vector goal = com_defence_get_goal(registry, 1u);
  if (!isfinite(goal.x) || !isfinite(goal.y) || !isfinite(goal.z) ||
      fabsf(goal.x) < 10.0f || fabsf(goal.x) > 80.0f || fabsf(goal.z) > 0.1f) return 0u;
  const float sign = goal.x < 0.0f ? -1.0f : 1.0f;
  const float scale = fmaxf(0.55f, fminf(1.0f, fabsf(goal.x)/52.5f));
  const uint32_t level = com_defence_u32(team, 0xa294u);
  if (sign*bx < (10.0f - (float)level*0.04f)*scale) return 0u;
  const uint32_t limit = 1u + level/200u;
  const float radius = (9.0f + (float)level*0.015f)*scale;
  const void *match = com_defence_pointer(views.global, 0x4f0u);
  float px[11], pz[11];
  uint32_t available = 0u, count = 0u, reserve = UINT32_MAX;
  float reserve_score = INFINITY;
  /* Leave a goal-side actor in the native shape/cover pipeline. Prefer a
   * native cover actor; never turn every free teammate into a man marker. */
  for (uint32_t order = 0; order < 11u; ++order) {
    const uint32_t player = order + 11u;
    void *cursor = NULL;
    if (player == primary || player == follow || player == read_primary || player == read_follow ||
        !((const uint8_t *)match)[0x1708u + player] ||
        !com_defence_mark_action(com_defence_u32(team, 0xa2a0u + order*4u)) ||
        !com_defence_mark_action(com_defence_u32(views.read[1], 0xa2a0u + order*4u)) ||
        !com_defence_live_defender(player, &cursor) ||
        (cursor && !((const uint8_t *)cursor)[0xdu]) ||
        !com_defence_u32(team, 0x4c00u + order*4u)) continue;
    const uint32_t program = com_defence_u32(team, 0xb748u + order*4u);
    const uint32_t previous_program = com_defence_u32(views.read[1], 0xb748u + order*4u);
    if (program == 36u || program == 43u || previous_program == 36u || previous_program == 43u ||
        !com_defence_position(com_defence_get_move(views.global, player), &px[order], &pz[order])) continue;
    available |= 1u << order;
    ++count;
    if (sign*(px[order] - bx) < 0.0f) continue;
    const float dx = px[order] - (bx + sign*5.0f*scale), dz = pz[order] - 0.65f*bz;
    float score = dx*dx + dz*dz;
    if (com_defence_u32(team, 0xa2a0u + order*4u) == 50u) score -= 16.0f*scale*scale;
    if (score < reserve_score) { reserve_score = score; reserve = order; }
  }
  if (count < 2u || reserve >= 11u) return 0u;
  available &= ~(1u << reserve);
  /* Freeze ambiguity exclusions before any assignment changes this frame. */
  uint32_t blocked = 0u, seen = 0u;
  for (uint32_t o = 0; o < 11u; ++o) {
    const uint32_t target = com_defence_u32(team, 0x558u + o*4u);
    if (target >= 11u) continue;
    const uint32_t bit = 1u << target;
    if ((seen & bit) || !(available & (1u << o))) blocked |= bit;
    seen |= bit;
  }
  uint32_t targets = 0u, visited = (1u << *owner) | blocked;
  for (uint32_t assignment = 0; assignment < limit && available; ) {
    uint32_t target = UINT32_MAX;
    float tx = 0.0f, tz = 0.0f, danger = INFINITY;
    for (uint32_t p = 0; p < 11u; ++p) {
      float x, z;
      if ((visited & (1u << p)) || !((const uint8_t *)match)[0x1708u + p] ||
          !com_defence_u32(views.read[0], 0x4c00u + p*4u) ||
          !com_defence_position(com_defence_get_move(views.global, p), &x, &z)) continue;
      const float dx = x - bx, dz = z - bz;
      if (sign*x < -4.0f*scale || sign*(x - bx) < -3.0f*scale ||
          fabsf(x) > fabsf(goal.x) + 1.0f || dx*dx + dz*dz > 1024.0f*scale*scale) continue;
      /* Instruction14 receives a target, not the marker. Reject duplicates
       * and targets owned by a protected/reserved actor so it cannot tighten
       * an unrelated native assignment through that target-only interface. */
      unsigned owners = 0u;
      int protected = 0;
      for (uint32_t o = 0; o < 11u; ++o)
        if (com_defence_u32(team, 0x558u + o*4u) == p) {
          ++owners;
          if (!(available & (1u << o))) protected = 1;
        }
      if (protected || owners > 1u) continue;
      const float gx = goal.x - x;
      const float score = gx*gx + 1.25f*z*z + 0.1f*(dx*dx + dz*dz);
      if (score < danger) { danger = score; target = p; tx = x; tz = z; }
    }
    if (target >= 11u) break;
    visited |= 1u << target;
    uint32_t marker = UINT32_MAX;
    uint32_t existing = UINT32_MAX;
    for (uint32_t o = 0; o < 11u; ++o)
      if (com_defence_u32(team, 0x558u + o*4u) == target) existing = o;
    float cost = INFINITY;
    for (uint32_t o = 0; o < 11u; ++o) {
      if (!(available & (1u << o)) || (existing < 11u && existing != o)) continue;
      const float dx = px[o] - tx, dz = pz[o] - tz;
      if (dx*dx + dz*dz > radius*radius || sign*dx < -6.0f*scale) continue;
      const float wrong_side = fmaxf(0.0f, -sign*dx);
      float score = dx*dx + 1.5f*dz*dz + 3.0f*wrong_side*wrong_side;
      if (com_defence_u32(views.read[1], 0x558u + o*4u) == target) score -= 9.0f*scale*scale;
      if (score < cost) { cost = score; marker = o; }
    }
    if (marker >= 11u) continue;
    com_defence_set_mark(team, marker, target);
    com_defence_set_action(team, marker, 54u);
    actors[target] = marker + 11u;
    targets |= 1u << target;
    available &= ~(1u << marker);
    ++assignment;
  }
  return targets;
}

static void com_defence_marks_at(uintptr_t caller, void *self, const void *input,
    void *team, uint32_t period, uint32_t phase) {
  void *previous_team = com_defence_mark_team;
  const uint32_t previous_scope = com_defence_mark_scope;
  const uint32_t *previous_actors = com_defence_mark_scope_actors;
  uint32_t actors[11];
  for (unsigned i = 0; i < 11u; ++i) actors[i] = UINT32_MAX;
  uint32_t carrier = UINT32_MAX;
  const int eligible = caller && caller == com_defence_marks_caller && com_defence_cpu_team(team, 1);
  const uint32_t targets = eligible ? com_defence_mark_plan(input, team, &carrier, actors) : 0u;
  com_defence_mark_team = eligible ? team : NULL;
  const uint32_t tight = eligible && com_defence_u32(team, 0xa294u) >= 400u ? targets : 0u;
  com_defence_mark_scope = tight;
  com_defence_mark_scope_actors = actors;
  com_defence_marks_original(self, input, team, period, phase);
  com_defence_mark_team = previous_team;
  com_defence_mark_scope = previous_scope;
  com_defence_mark_scope_actors = previous_actors;
  if (eligible) {
    __atomic_store_n(&com_defence_mark_targets, 0u, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 11u; ++i)
      __atomic_store_n(&com_defence_mark_actors[i], actors[i], __ATOMIC_RELEASE);
    __atomic_store_n(&com_defence_mark_carrier, carrier, __ATOMIC_RELEASE);
    __atomic_store_n(&com_defence_mark_targets, tight, __ATOMIC_RELEASE);
    if (targets && COM_VERBOSE && __atomic_fetch_add(&com_defence_mark_reports, 1u, __ATOMIC_RELAXED) < 3u) {
      char text[150];
      snprintf(text, sizeof(text), "v141 level=%u carrier=%u targets=%03x tight=%03x; native marking and cover",
          com_defence_u32(team, 0xa294u), carrier, targets, tight);
      scene_runtime_note("COM marking", text);
    }
  }
}

static __attribute__((noinline)) void com_defence_marks(void *self, const void *input,
    void *team, uint32_t period, uint32_t phase) {
  com_defence_marks_at((uintptr_t)__builtin_return_address(0), self, input, team, period, phase);
}

static int com_defence_mark_pair(const void *team, uint32_t target, uint32_t actor) {
  if (!team || target >= 11u || actor < 11u || actor >= 22u) return 0;
  for (uint32_t order = 0; order < 11u; ++order)
    if (com_defence_u32(team, 0x558u + order*4u) == target && order + 11u != actor) return 0;
  const uint32_t order = actor - 11u;
  const uint32_t program = com_defence_u32(team, 0xb748u + order*4u);
  return com_defence_u32(team, 0x558u + order*4u) == target &&
      com_defence_u32(team, 0xa2a0u + order*4u) == 54u && program != 36u && program != 43u;
}

static int com_defence_hard_at(uintptr_t caller, const void *registry,
    uint32_t side, uint32_t kind, uint32_t target) {
  if (!caller || side != 1u || kind != 14u || target >= 11u) return 0;
  const uint32_t bit = 1u << target;
  if (caller == com_defence_hard_callers[0] || caller == com_defence_hard_callers[1] ||
      caller == com_defence_hard_callers[2])
    return (com_defence_mark_scope & bit) && com_defence_mark_scope_actors &&
        com_defence_cpu_team(com_defence_mark_team, 1) &&
        com_defence_mark_pair(com_defence_mark_team, target, com_defence_mark_scope_actors[target]);
  if (caller != com_defence_hard_callers[3] ||
      !(__atomic_load_n(&com_defence_mark_targets, __ATOMIC_ACQUIRE) & bit)) return 0;
  com_defence_team_views views;
  uint32_t carrier;
  float x, z;
  if (!com_defence_views(&views) ||
      com_defence_u32(views.read[1], 0xa294u) < 400u ||
      !com_defence_mark_context(registry, views.read[1], &carrier, &x, &z) ||
      carrier != __atomic_load_n(&com_defence_mark_carrier, __ATOMIC_ACQUIRE) || carrier == target) return 0;
  const uint32_t actor = __atomic_load_n(&com_defence_mark_actors[target], __ATOMIC_ACQUIRE);
  if (!com_defence_mark_pair(views.read[1], target, actor) ||
      actor == com_defence_u32(views.read[1], 0x7cu) || actor == com_defence_u32(views.read[1], 0x78u)) return 0;
  void *cursor = NULL;
  const void *match = com_defence_pointer(views.global, 0x4f0u);
  return com_defence_live_defender(actor, &cursor) == views.read[1] &&
      (!cursor || ((const uint8_t *)cursor)[0xdu]) &&
      ((const uint8_t *)match)[0x1708u + actor] && ((const uint8_t *)match)[0x1708u + target] &&
      com_defence_u32(views.read[0], 0x4c00u + target*4u) != 0u;
}

static __attribute__((noinline)) int com_defence_instruction(const void *registry,
    uint32_t side, uint32_t kind, uint32_t target) {
  const uintptr_t caller = (uintptr_t)__builtin_return_address(0);
  const int original = com_defence_instruction_original(registry, side, kind, target);
  return original || com_defence_hard_at(caller, registry, side, kind, target);
}

static float com_defence_support_radius(uint32_t level, float goal_x) {
  if (level < 500u || !isfinite(goal_x) || fabsf(goal_x) < 10.0f || fabsf(goal_x) > 80.0f)
    return 0.0f;
  const float scale = fmaxf(0.55f, fminf(1.0f, fabsf(goal_x) / 52.5f));
  return (7.0f + (float)(level - 500u) * 0.045f) * scale;
}

static uint32_t com_defence_support_pick(const void *registry, void *team,
    uint32_t primary, float x, float z, uint32_t level) {
  if (level < 500u || !com_defence_get_goal) return UINT32_MAX;
  const com_defence_vector goal = com_defence_get_goal(registry, 1u);
  const float radius = com_defence_support_radius(level, goal.x);
  if (radius == 0.0f) return UINT32_MAX;
  const float sign = goal.x < 0.0f ? -1.0f : 1.0f;
  const void *global = com_defence_registry();
  if (!global) return UINT32_MAX;
  const void *read = com_defence_get_team_ai(global, 1u);
  if (!read) return UINT32_MAX;
  const uint32_t follow = com_defence_u32(team, 0x78u);
  const uint32_t read_follow = com_defence_u32(read, 0x78u);
  uint32_t best = UINT32_MAX, cover = 0u;
  float best_score = INFINITY;
  for (uint32_t order = 0u; order < 11u; ++order) {
    const uint32_t player = order + 11u;
    const uint32_t action = com_defence_u32(team, 0xa2a0u + order * 4u);
    const uint32_t read_action = com_defence_u32(read, 0xa2a0u + order * 4u);
    const int press_role = action == 0u || action == 1u || action == 50u || action == 51u || action == 52u;
    const int cover_role = action == 50u || action == 54u || action == 55u;
    if (player == primary || player == follow || player == read_follow ||
        (!press_role && !cover_role) ||
        (!com_defence_mark_action(read_action) && read_action != 51u && read_action != 52u)) continue;
    const uint32_t program = com_defence_u32(team, 0xb748u + order * 4u);
    const uint32_t read_program = com_defence_u32(read, 0xb748u + order * 4u);
    float px, pz;
    if (program == 36u || program == 43u || read_program == 36u || read_program == 43u ||
        !com_defence_pressure_actor(team, player, &px, &pz)) continue;
    const float dx = px - x, dz = pz - z;
    const float distance = dx * dx + dz * dz, depth = sign * dx;
    if (depth >= 1.0f && (cover_role || action <= 1u)) cover |= 1u << order;
    if (!press_role || distance > radius * radius || depth < -2.0f) continue;
    /* A second defender closes from the goal side or flank. Keep the existing
     * native Press when it is already in a comparable position. */
    const float score = distance + 2.0f * fmaxf(0.0f, -depth) +
        (action == 50u ? 2.0f : 0.0f) - (action == 52u ? 4.0f : 0.0f);
    if (score < best_score) { best = player; best_score = score; }
  }
  if (best >= 22u || !(cover & ~(1u << (best - 11u)))) return UINT32_MAX;
  return best;
}

static void com_defence_team(void *self, const void *input, void *team, int mode) {
  com_defence_team_original(self, input, team, mode);
  /* Later native surround/mark passes can normalize 58 to 51/52. Restore
   * only this still-admitted primary's ordinary role before native commit. */
  const uint32_t player = __atomic_load_n(&com_defence_pressure_player, __ATOMIC_ACQUIRE);
  if (!com_defence_cover_team(team)) return;
  uint32_t support = UINT32_MAX;
  if (player < 11u || player >= 22u) {
    __atomic_store_n(&com_defence_support, support, __ATOMIC_RELEASE);
    return;
  }
  uint32_t carrier;
  float x, z, distance;
  const void *registry = input ? com_defence_pointer(input, 0u) : NULL;
  const uint32_t action = com_defence_u32(team, 0xa2a0u + (player - 11u) * 4u);
  if ((action == 51u || action == 52u || action == 58u) &&
      com_defence_pressure_target(registry, team, &carrier, &x, &z) &&
      carrier == __atomic_load_n(&com_defence_pressure_carrier, __ATOMIC_ACQUIRE) &&
      com_defence_pressure_candidate(team, player, x, z, &distance)) {
    com_defence_primary(team, player);
    const uint32_t level = com_defence_u32(team, 0xa294u);
    const float radius = com_defence_pressure_radius(level);
    if (distance <= radius * radius) {
      const uint32_t secondary = com_defence_support_pick(registry, team, player, x, z, level);
      if (secondary < 22u) {
        const uint32_t order = secondary - 11u;
        if (com_defence_u32(team, 0xa2a0u + order * 4u) != 52u) {
          com_defence_clear_action(team, order);
          com_defence_set_action(team, order, 52u);
        }
        support = (carrier << 8) | secondary;
      }
    }
  }
  const uint32_t previous = __atomic_exchange_n(&com_defence_support, support, __ATOMIC_ACQ_REL);
  if (support != UINT32_MAX && support != previous &&
      COM_VERBOSE && __atomic_fetch_add(&com_defence_support_reports, 1u, __ATOMIC_RELAXED) < 8u) {
    char message[100];
    snprintf(message, sizeof(message), "v145 primary=%u support=%u carrier=%u; cover retained",
        player, support & 255u, support >> 8);
    scene_runtime_note("COM support press", message);
  }
}

static void com_defence_matchup(void *self, const void *input, void *team) {
  if (!com_defence_cover_team(team)) {
    com_defence_matchup_original(self, input, team);
    return;
  }
  uint32_t carrier = UINT32_MAX;
  const uint32_t previous = __atomic_load_n(&com_defence_pressure_player, __ATOMIC_ACQUIRE);
  const uint32_t best = com_defence_pressure_pick(
      input ? com_defence_pointer(input, 0u) : NULL, team, &carrier);
  __atomic_store_n(&com_defence_pressure_player, UINT32_MAX, __ATOMIC_RELEASE);
  uint32_t marks[11], saved_primary = UINT32_MAX;
  int marked = 0;
  if (best != UINT32_MAX) {
    /* V138 waited for an existing marker of the carrier. Unmarked backs
     * could therefore hold the ball beside an idle opposing forward. Give
     * the ORIGINAL selector a temporary nearest-player nomination instead.
     * It still owns dribble/trap/kick, keeper-distance and program admission.
     * This array belongs to the current locked write payload; restore every
     * entry before any later marking/cover pass or native publication. */
    memcpy(marks, (const uint8_t *)team + 0x558u, sizeof(marks));
    /* Native refusal leaves +0x7c untouched, including last frame's choice.
     * Detect a fresh native write with a private sentinel. The pinned selector
     * only reads this field after initializing it in its scripted branch.
     * Keep its ordinary invalid value (255) distinct from our sentinel. */
    saved_primary = com_defence_u32(team, 0x7cu);
    const uint32_t untouched = UINT32_MAX;
    memcpy((uint8_t *)team + 0x7cu, &untouched, sizeof(untouched));
    for (uint32_t order = 0; order < 11u; ++order) {
      uint32_t target = marks[order];
      if (target == carrier) { marked = 1; target = 255u; }
      if (order == best - 11u) target = carrier;
      memcpy((uint8_t *)team + 0x558u + order * 4u, &target, sizeof(target));
    }
    __atomic_fetch_add(&com_defence_selection_ticks, 1u, __ATOMIC_RELAXED);
    if (!marked) __atomic_fetch_add(&com_defence_unmarked_ticks, 1u, __ATOMIC_RELAXED);
  }
  com_defence_matchup_original(self, input, team);
  if (best == UINT32_MAX) return;
  memcpy((uint8_t *)team + 0x558u, marks, sizeof(marks));
  const uint32_t native_primary = com_defence_u32(team, 0x7cu);
  const int admitted = native_primary == best &&
      com_defence_u32(team, 0xa2a0u + (best - 11u) * 4u) == 58u;
  if (native_primary == UINT32_MAX)
    memcpy((uint8_t *)team + 0x7cu, &saved_primary, sizeof(saved_primary));
  /* A native early exit or a different scripted selection stays authoritative.
   * Never fabricate a successful selection after the original refused it. */
  if (admitted) {
    com_defence_primary(team, best);
    __atomic_store_n(&com_defence_pressure_carrier, carrier, __ATOMIC_RELEASE);
    __atomic_store_n(&com_defence_pressure_player, best, __ATOMIC_RELEASE);
    __atomic_fetch_add(&com_defence_selected_ticks, 1u, __ATOMIC_RELAXED);
    if (best != previous &&
        COM_VERBOSE && __atomic_fetch_add(&com_defence_pressure_reports, 1u, __ATOMIC_RELAXED) < 4u) {
      char text[160];
      snprintf(text, sizeof(text), "v139 primary=%u role=%u carrier=%u previously_marked=%u level=%u",
          best, com_defence_u32(team, 0x4c00u + (best - 11u) * 4u), carrier,
          (unsigned)marked, com_defence_u32(team, 0xa294u));
      scene_runtime_note("COM defence", text);
    }
  }
  if (!COM_VERBOSE) return;
  const uint32_t ticks = __atomic_load_n(&com_defence_selection_ticks, __ATOMIC_RELAXED);
  if (ticks && ticks % 300u == 0u &&
      __atomic_fetch_add(&com_defence_chain_reports, 1u, __ATOMIC_RELAXED) < 12u) {
    char text[220];
    snprintf(text, sizeof(text),
        "v139 nominations=%u unmarked=%u selected=%u commands=%u press=%u last=%u native=%u carrier=%u",
        ticks, __atomic_load_n(&com_defence_unmarked_ticks, __ATOMIC_RELAXED),
        __atomic_load_n(&com_defence_selected_ticks, __ATOMIC_RELAXED),
        __atomic_load_n(&com_defence_command_ticks, __ATOMIC_RELAXED),
        __atomic_load_n(&com_defence_press_ticks, __ATOMIC_RELAXED),
        best, native_primary, carrier);
    scene_runtime_note("COM pressure chain", text);
  }
}

static int com_defence_should_press(const void *registry, uint32_t player) {
  if (player != __atomic_load_n(&com_defence_pressure_player, __ATOMIC_ACQUIRE)) return 0;
  void *team = com_defence_live_defender(player, NULL);
  uint32_t carrier;
  float x, z, distance;
  if (!team || com_defence_u32(team, 0x7cu) != player ||
      !com_defence_pressure_target(registry, team, &carrier, &x, &z) ||
      carrier != __atomic_load_n(&com_defence_pressure_carrier, __ATOMIC_ACQUIRE) ||
      !com_defence_pressure_candidate(team, player, x, z, &distance)) return 0;
  const uint32_t level = com_defence_u32(team, 0xa294u);
  float radius = com_defence_pressure_radius(level);
  if (com_defence_get_goal) {
    const com_defence_vector goal = com_defence_get_goal(registry, 1u);
    if (isfinite(goal.x) && fabsf(goal.x) >= 10.0f && fabsf(goal.x) <= 80.0f &&
        fabsf(goal.x - x) <= fabsf(goal.x)*0.38f)
      radius += 1.0f + (float)level/300.0f;
  }
  return distance <= radius * radius;
}

static uint32_t com_defence_matchup_action(const void *input, const void *constant) {
  const uint32_t action = com_defence_matchup_action_original(input, constant);
  /* Keep native contact, tackle, special and keeper results. Close ground
   * pressure should approach a stationary carrier instead of waiting in Delay. */
  const int selected = input && com_defence_should_press(
      com_defence_pointer(input, 0x38u), com_defence_u32(input, 4u));
  const uint32_t result = action == 51u && selected ? 52u : action;
  if (selected) {
    __atomic_fetch_add(&com_defence_command_ticks, 1u, __ATOMIC_RELAXED);
    if (result == 52u)
      __atomic_fetch_add(&com_defence_press_ticks, 1u, __ATOMIC_RELAXED);
  }
  return result;
}

static int com_defence_convert(const void *registry, const uint32_t *player) {
  const int original = com_defence_convert_original(registry, player);
  if (!original || !player) return original;
  if (*player == __atomic_load_n(&com_defence_pressure_player, __ATOMIC_ACQUIRE))
    return com_defence_should_press(registry, *player) ? 0 : original;
  const uint32_t support = __atomic_load_n(&com_defence_support, __ATOMIC_ACQUIRE);
  if (!com_defence_get_goal || support == UINT32_MAX || *player != (support & 255u)) return original;
  const uint32_t primary = __atomic_load_n(&com_defence_pressure_player, __ATOMIC_ACQUIRE);
  void *team = com_defence_live_defender(*player, NULL);
  uint32_t carrier;
  float x, z, distance;
  /* TeamDefence also queries conversion on its write phase. Only keep the
   * extra Press once it is visible to the player in the native read snapshot. */
  if (!team || primary < 11u || primary >= 22u ||
      com_defence_u32(team, 0x7cu) != primary ||
      com_defence_u32(team, 0xa2a0u + (*player - 11u) * 4u) != 52u ||
      !com_defence_pressure_target(registry, team, &carrier, &x, &z) || carrier != (support >> 8) ||
      !com_defence_pressure_candidate(team, *player, x, z, &distance)) return original;
  const float radius = com_defence_support_radius(com_defence_u32(team, 0xa294u),
      com_defence_get_goal(registry, 1u).x);
  return radius > 0.0f && distance <= radius * radius ? 0 : original;
}

#ifndef COM_DEFENCE_HOST_TEST
static int com_defence_guard(so_module *module, uintptr_t offset,
    uint32_t size, uint32_t expected) {
  if (offset > module->load_size || size > module->load_size - offset) return 0;
  const uint8_t *bytes = (const uint8_t *)module->load_base + offset;
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 16777619u;
  return hash == expected;
}
static void install_com_defence(so_module *module) {
  if (!module || !module->load_base || !module->load_virtbase) return;
  static const struct { const char *symbol; uint32_t size, hash; } abi[] = {
    {"_ZN5match8registry10CursorData9ChangeCpuEb", 80u, 0x4b2b8a2bu},
    {"_ZN5match8registry14GlobalRegistry19GetInstanceForRetryEv", 16u, 0xe64bd888u},
    {"_ZN5match13CommandPlayer15SetCursorPlayerERNS_8registry11CommandDataERKNS_22CommandPlayerInputDataEb", 388u, 0x0ff9a70du},
    {"_ZN5match8registry10TeamAIInfo11SetComLevelENS_8ComLevelE8HomeAway", 12u, 0xc6afee6cu},
    {"_ZN5match8registry10TeamAIInfo13SetIsCostOverEb", 16u, 0xa2d0efa0u},
    {"_ZNK5match8registry10CursorData21IsValidPersonalDataIdEv", 16u, 0xaec792a5u},
    {"_ZNK5match8registry10TeamAIInfo11GetComLevelEv", 60u, 0xe3cc157fu},
    {"_ZNK5match8registry14GlobalRegistry13GetTeamAIInfoE8HomeAway", 36u, 0x29ba246cu},
    {"_ZNK5match8registry10CursorInfo11GetCursorNoE8PlayerNo", 496u, 0x46f740d3u},
    {"_ZN5match6Player4MainERNS_8registry10PlayerInfoE", 4084u, 0xb74bf1d2u},
    {"_ZN5match6Player22UpdatePlayerActionKindERjRKNS_2ai11InputAIDataERNS2_12OutputAIDataEPKNS_8registry10PadCommandERNS8_10PlayerInfoE", 2996u, 0x568f4a1cu},
    {"_ZN5match2ai13GetDelayPointEPKNS_8registry8RegistryE8PlayerNoS5_NS_16CutDirectionKindEf", 1828u, 0xe20dec49u},
    {"_ZN5match6player11ActionDelay15UpdateMovePointERKNS_2ai11InputAIDataE", 4256u, 0x8d1d9614u},
    {"_ZN5match2ai12DefenceCover6UpdateERKNS0_16TeamDefenceInputERNS_8registry10TeamAIInfoE", 11324u, 0x008f205du},
    {"_ZNK8constant8Constant7GetDataE12ConstantKind", 24u, 0xb2a4640eu},
    {"_ZN8constant12DefenceCover6CreateEv", 80u, 0x7c5fefb4u},
    {"_ZN8constant12DefenceCover10LoadBinaryEPvj", 284u, 0xd9cb6427u},
    {"_ZN5match2ai11TeamDefence6UpdateERKNS0_16TeamDefenceInputERNS_8registry10TeamAIInfoEb", 2240u, 0xf82cab74u},
    {"_ZN5match2ai21IsPressConvertToDelayEPKNS_8registry8RegistryERK8PlayerNo", 2120u, 0x0fb4ade7u},
    {"_ZNK5match8registry14GlobalRegistry13GetPlayerMoveE8PlayerNo", 36u, 0xf0c815dfu},
    {"_ZN5match8registry4util15GetKeepPlayerNoEPKNS0_8RegistryEi", 100u, 0x97f959a4u},
    {"_ZNK5match8registry8BallInfo8GetTransEv", 20u, 0xed74ae67u},
    {"_ZN5match8registry10TeamAIInfo15SetPlayerActionE7OrderNoNS_16PlayerActionKindE", 84u, 0xd4ab6fd9u},
    {"_ZN5match2ai11TeamDefence19UpdateMatchUpPlayerERKNS0_16TeamDefenceInputERNS_8registry10TeamAIInfoE", 1484u, 0xab3b815du},
    {"_ZN5match8registry10TeamAIInfo21ClearPlayerActionInfoE7OrderNo", 128u, 0xefa148a3u},
    {"_ZN5match2ai16GetMatchupActionERKNS0_11InputAIDataERKN8constant8ConstantE", 6180u, 0x482c8058u},
    {"_ZN6common8Registry7Manager8ReadLockEPNS0_4BaseEPPv", 32u, 0xde8f26e1u},
    {"_ZN6common8Registry7Manager9WriteLockEPNS0_4BaseEPPv", 60u, 0x3d07053eu},
    {"_ZN6common8Registry7Manager20CommitAndWriteUnlockEPNS0_4BaseE", 44u, 0xb934f47fu},
    {"_ZN6common8Registry4CopyIN5match8registry10TeamAIInfoEE7ObjCopyEPvS6_", 16u, 0xff8b6bf7u},
    {"_ZN5match8registry10TeamAIInfoaSERKS1_", 1352u, 0xfccd1547u},
    {"_ZN5match8registry14GlobalRegistry8OpenReadEv", 4776u, 0xc9da05a4u},
    {"_ZN6common8Registry4CopyIN5match8registry10TeamAIInfoEE8RegisterEPKcS7_", 320u, 0x7d7a53fcu},
    {"_ZN5match2ai11DefenceMark13UpdateMarkPosERKNS0_16TeamDefenceInputERNS_8registry10TeamAIInfoEjj", 1460u, 0x985ad4a3u},
    {"_ZN5match8registry10TeamAIInfo13SetMarkTargetE7OrderNo8PlayerNo", 12u, 0xd906dc46u},
    {"_ZN5match8registry4util10GetGoalPosEPKNS0_8RegistryE8HomeAway", 64u, 0x26ac9803u},
    {"_ZN5match8registry4util17IsInstructionExecEPKNS0_8RegistryE8HomeAwayNS_5input15InstructionKindE8PlayerNo", 388u, 0x1d5b63ecu},
    {"_ZN5match2ai11DefenceMark16GetMarkPosSingleERKNS0_16TeamDefenceInputERNS_8registry10TeamAIInfoE8PlayerNo", 8144u, 0x096fb7ddu},
    {"_ZN5match2ai11DefenceMark16CalcApproachRateERKNS0_16TeamDefenceInputERKNS_8registry10TeamAIInfoERK8PlayerNoSB_fRfb", 3888u, 0x6eae7aabu},
    {"_ZN5match2ai15GetMarkPositionERKNS0_11InputAIDataE", 1432u, 0x8e0fb08cu},
    {"_ZN5match6player10ActionMark12GetMovePointERKNS_2ai11InputAIDataERNS2_12OutputAIDataE", 276u, 0xbfd2e212u}
  };
  uintptr_t entries[sizeof(abi) / sizeof(abi[0])];
  const uintptr_t base = (uintptr_t)module->load_virtbase;
  for (unsigned i = 0; i < sizeof(abi) / sizeof(abi[0]); ++i) {
    entries[i] = so_try_find_addr_rx(module, abi[i].symbol);
    if (!entries[i] || entries[i] < base ||
        !com_defence_guard(module, entries[i] - base, abi[i].size, abi[i].hash)) goto unavailable;
  }
  if (!com_defence_guard(module, 0x392c590u, 16u, 0x70ab7178u) ||
      !com_defence_guard(module, 0x387f020u, 16u, 0x91218c80u) ||
      !com_defence_guard(module, 0x38493a0u, 16u, 0x8a792d47u) ||
      !com_defence_guard(module, 0x385adb0u, 16u, 0x90717325u) ||
      !com_defence_guard(module, 0x3858eb0u, 16u, 0x6c431883u) ||
      !com_defence_guard(module, 0x386f5c0u, 16u, 0xfb5f9833u) ||
      !com_defence_guard(module, 0x38c3790u, 16u, 0x1ef10b68u) ||
      !com_defence_guard(module, 0x38d2880u, 16u, 0x904b77b6u) ||
      !com_defence_guard(module, 0x381db70u, 16u, 0xf6b6a412u) ||
      !com_defence_guard(module, 0x38089a0u, 16u, 0x0a4d98b5u) ||
      !com_defence_guard(module, 0x3870050u, 16u, 0x2b51159eu) ||
      !com_defence_guard(module, 0x38ef880u, 16u, 0x379f4842u) ||
      !com_defence_guard(module, 0x38b8da0u, 16u, 0xd481bbf4u) ||
      !com_defence_guard(module, 0x38f71e0u, 16u, 0xb190c557u)) goto unavailable;
  com_defence_change_cpu = (void *)entries[0];
  com_defence_registry = (void *)entries[1];
  com_defence_command_original = (void *)entries[2];
  com_defence_level_original = (void *)entries[3];
  com_defence_cost_original = (void *)entries[4];
  com_defence_get_team_ai = (void *)entries[7];
  com_defence_get_cursor = (void *)entries[8];
  com_defence_player_main_original = (void *)entries[9];
  com_defence_action_original = (void *)entries[10];
  com_defence_delay_original = (void *)entries[11];
  com_defence_delay_callers[0] = base + 0x6711c24u;
  com_defence_delay_callers[1] = base + 0x6711dd4u;
  com_defence_cover_original = (void *)entries[13];
  com_defence_constant_original = (void *)entries[14];
  com_defence_cover_caller = base + 0x6376f58u;
  com_defence_team_original = (void *)entries[17];
  com_defence_convert_original = (void *)entries[18];
  com_defence_get_move = (void *)entries[19];
  com_defence_get_carrier = (void *)entries[20];
  com_defence_get_ball_position = (void *)entries[21];
  com_defence_set_action = (void *)entries[22];
  com_defence_matchup_original = (void *)entries[23];
  com_defence_clear_action = (void *)entries[24];
  com_defence_matchup_action_original = (void *)entries[25];
  com_defence_marks_original = (void *)entries[33];
  com_defence_set_mark = (void *)entries[34];
  com_defence_get_goal = (void *)entries[35];
  com_defence_instruction_original = (void *)entries[36];
  com_defence_marks_caller = base + 0x6372f04u;
  com_defence_hard_callers[0] = base + 0x6388f1cu;
  com_defence_hard_callers[1] = base + 0x6388ffcu;
  com_defence_hard_callers[2] = base + 0x638b714u;
  com_defence_hard_callers[3] = base + 0x641a1b4u;
  /* PLT-only detours leave all original exported bodies callable. */
  hook_arm64((uintptr_t)module->load_base + 0x392c590u, (uintptr_t)com_defence_command);
  hook_arm64((uintptr_t)module->load_base + 0x387f020u, (uintptr_t)com_defence_level);
  hook_arm64((uintptr_t)module->load_base + 0x38493a0u, (uintptr_t)com_defence_cost);
  hook_arm64((uintptr_t)module->load_base + 0x385adb0u, (uintptr_t)com_defence_player_main);
  hook_arm64((uintptr_t)module->load_base + 0x3858eb0u, (uintptr_t)com_defence_action);
  hook_arm64((uintptr_t)module->load_base + 0x386f5c0u, (uintptr_t)com_defence_delay_point);
  hook_arm64((uintptr_t)module->load_base + 0x38c3790u, (uintptr_t)com_defence_cover);
  hook_arm64((uintptr_t)module->load_base + 0x38d2880u, (uintptr_t)com_defence_constant);
  hook_arm64((uintptr_t)module->load_base + 0x381db70u, (uintptr_t)com_defence_team);
  hook_arm64((uintptr_t)module->load_base + 0x38089a0u, (uintptr_t)com_defence_convert);
  hook_arm64((uintptr_t)module->load_base + 0x3870050u, (uintptr_t)com_defence_matchup);
  hook_arm64((uintptr_t)module->load_base + 0x38ef880u, (uintptr_t)com_defence_matchup_action);
  hook_arm64((uintptr_t)module->load_base + 0x38b8da0u, (uintptr_t)com_defence_marks);
  hook_arm64((uintptr_t)module->load_base + 0x38f71e0u, (uintptr_t)com_defence_instruction);
  com_defence_prepare_match();
  com_defence_installed = 1u;
  scene_runtime_note("COM defence", "v145 longer high-level pressure and one native support press; off-ball marking retained");
  return;
unavailable:
  scene_runtime_note("COM defence", "Native ABI mismatch; COM guards not installed");
}
#endif

#undef COM_VERBOSE
