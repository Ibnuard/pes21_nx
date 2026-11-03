/* Local one-player COM ownership and difficulty contract. v131 also trials
 * FL26's half-distance defensive cushion in two verified native callsites.
 * This is an adapted policy, not a port of the PC AI or player attributes.
 * Include before native_pad_lab.inc, after the exhibition settings state. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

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
  if (corrected && com_defence_report_available()) {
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

/* Bound SetComLevel observations and the live global registry must agree.
 * Never treat a stale pointer or an arbitrary away-side object as CPU proof.
 * Local career/cup adapters already place the user's team on native HOME. */
static void *com_defence_live_defender(uint32_t player, void **cursor_out) {
  if (cursor_out) *cursor_out = NULL;
  if (player < 11u || player >= 22u || !com_defence_local_single_player() ||
      !com_defence_registry || !com_defence_get_team_ai || !com_defence_get_cursor)
    return NULL;
  const void *global = com_defence_registry();
  if (!global) return NULL;
  void *away = __atomic_load_n(&com_defence_team_ai[1], __ATOMIC_ACQUIRE);
  void *home = __atomic_load_n(&com_defence_team_ai[0], __ATOMIC_ACQUIRE);
  if (!away || !home || away == home ||
      com_defence_get_team_ai(global, 1u) != away ||
      com_defence_get_team_ai(global, 0u) != home) return NULL;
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
    if (com_defence_repair_cursor(cursor) && com_defence_report_available())
      scene_runtime_note("COM defence", "Repaired selected COM before native Player::Main input admission");
  }
  com_defence_player_main_original(player, info);
}

static uint32_t com_defence_action(void *self, uint32_t *cursor_no,
    const void *input, void *output, const void *pad, void *info) {
  void *cursor = NULL;
  const uint32_t player = input ? com_defence_u32(input, 4u) : UINT32_MAX;
  void *away = com_defence_live_defender(player, &cursor);
  const uint32_t result = com_defence_action_original(self, cursor_no, input,
      output, pad, info);
  if (away && cursor) {
    const uint32_t stored = com_defence_u32(away, 0xa294u);
    const uint32_t effective = ((const uint8_t *)away)[0xa29cu] ? 0u : stored;
    const uint32_t cpu = ((const uint8_t *)cursor)[0xdu] != 0u;
    const uint32_t signature = ((result & 0xffffu) << 8) | (player << 2) |
        (pad != NULL ? 2u : 0u) | cpu;
    const uint32_t previous = __atomic_exchange_n(&com_defence_previous_observation,
        signature, __ATOMIC_RELAXED);
    if (signature != previous &&
        __atomic_fetch_add(&com_defence_admission_reports, 1u, __ATOMIC_RELAXED) < 12u) {
      char text[180];
      snprintf(text, sizeof(text),
          "defender=%u cpu=%u pad=%u action=%u configured=%u effective=%u",
          player, cpu, pad != NULL, result,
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
  if (__atomic_fetch_add(&com_defence_distance_reports, 1u, __ATOMIC_RELAXED) < 2u) {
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
    {"_ZN5match6player11ActionDelay15UpdateMovePointERKNS_2ai11InputAIDataE", 4256u, 0x8d1d9614u}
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
      !com_defence_guard(module, 0x386f5c0u, 16u, 0xfb5f9833u)) goto unavailable;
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
  /* PLT-only detours leave all original exported bodies callable. */
  hook_arm64((uintptr_t)module->load_base + 0x392c590u, (uintptr_t)com_defence_command);
  hook_arm64((uintptr_t)module->load_base + 0x387f020u, (uintptr_t)com_defence_level);
  hook_arm64((uintptr_t)module->load_base + 0x38493a0u, (uintptr_t)com_defence_cost);
  hook_arm64((uintptr_t)module->load_base + 0x385adb0u, (uintptr_t)com_defence_player_main);
  hook_arm64((uintptr_t)module->load_base + 0x3858eb0u, (uintptr_t)com_defence_action);
  hook_arm64((uintptr_t)module->load_base + 0x386f5c0u, (uintptr_t)com_defence_delay_point);
  com_defence_prepare_match();
  com_defence_installed = 1u;
  scene_runtime_note("COM defence", "Native admission guards and scoped FL26 defensive distance trial installed");
  return;
unavailable:
  scene_runtime_note("COM defence", "Native ABI mismatch; COM guards not installed");
}
#endif
