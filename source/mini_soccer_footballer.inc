/* Experimental one-player ownership. Include after mini_soccer_players.inc.
 * The engine's fixed-cursor support (3) owns the player; every unowned actor
 * continues through native team AI. No virtual second controller is created. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>

static uint32_t mini_footballer_installed, mini_footballer_selected;
static uint32_t mini_footballer_seed, mini_footballer_member = 255u;
static uint32_t mini_footballer_waiting_plan;
static uint32_t mini_footballer_use_live_entry;
static uint32_t mini_footballer_actor = 255u;
static const void *(*mini_footballer_get_orders)(const void *, uint32_t);
static uint32_t (*mini_footballer_get_player)(const void *, uint32_t);
static const void *mini_footballer_last_info;
static uint32_t mini_footballer_last_slot = 24u;
static uint8_t mini_footballer_old_support;
static uint32_t mini_footballer_old_override;

static uint32_t mini_footballer_read(const void *p, size_t offset) {
  uint32_t value;
  memcpy(&value, (const uint8_t *)p + offset, sizeof(value));
  return value;
}
static void mini_footballer_write(void *p, size_t offset, uint32_t value) {
  memcpy((uint8_t *)p + offset, &value, sizeof(value));
}
static void *mini_footballer_pointer(const void *p, size_t offset) {
  void *value;
  memcpy(&value, (const uint8_t *)p + offset, sizeof(value));
  return value;
}
static int mini_soccer_footballer_available(void) {
  return PES_MINI_SOCCER_EXPERIMENT &&
      __atomic_load_n(&mini_footballer_installed, __ATOMIC_ACQUIRE);
}
static int mini_soccer_footballer_active(void) {
  return mini_soccer_active() &&
      __atomic_load_n(&mini_footballer_selected, __ATOMIC_ACQUIRE) &&
      mini_soccer_footballer_available();
}
/* Called at the existing bootstrap boundary, including a rematch. Do not
 * dereference registry addresses retained from a previous fixture. */
static void mini_soccer_footballer_prepare_match(uint32_t seed) {
  mini_footballer_seed = seed;
  mini_footballer_member = mini_footballer_actor = 255u;
  /* The pre-match Hub may leave a ready mapping from its preview. A loader
   * query before the next Pre import must not select from that older lineup. */
  mini_footballer_waiting_plan = 1u;
  mini_footballer_use_live_entry = 0u;
  /* Keep only the restoration identity, never dereference it here. A rematch
   * may reuse the same live registry before tmpdb reload; losing the original
   * support profile here would then capture our own FIXED setting as native. */
}
static int mini_soccer_footballer_begin(uint32_t seed) {
  const uint32_t selected = mini_soccer_active() && mini_soccer_footballer_available();
  mini_soccer_footballer_prepare_match(seed);
  __atomic_store_n(&mini_footballer_selected, selected, __ATOMIC_RELEASE);
  return selected != 0u;
}
static void mini_soccer_footballer_end(void) {
  /* Restore lazily at a verified current-registry boundary, never by writing
   * through a pointer which may already have been destroyed by native Quit. */
  __atomic_store_n(&mini_footballer_selected, 0u, __ATOMIC_RELEASE);
}
static void *mini_footballer_live_info(void) {
  const void *global = mini_soccer_native_registry
      ? mini_soccer_native_registry() : NULL;
  return global ? mini_footballer_pointer(global, 0x310u) : NULL;
}
static uint32_t mini_footballer_resolve(void) {
  const MiniSoccerNativeTeam *team = &mini_soccer_native_teams[0];
  if (mini_footballer_waiting_plan || !team->ready ||
      mini_soccer_players_setup_failed()) return 255u;
  const void *global = mini_soccer_native_registry
      ? mini_soccer_native_registry() : NULL;
  const uint8_t *match = global ? mini_footballer_pointer(global, 0x4f0u) : NULL;
  if (!match) match = mini_soccer_native_match_info;
  if (mini_footballer_member == 255u) {
    uint32_t choices[6], count = 0;
    for (uint32_t actor = 0; actor < 11u; ++actor) {
      if (!(team->admitted & (1u << actor)) ||
          team->plan_slot[actor] == 0u || team->member_id[actor] >= 40u)
        continue;
      /* Admission alone is insufficient after a red card or injury. */
      if (match && !match[0x1708u + actor])
        continue;
      if (count < 6u) choices[count++] = actor;
    }
    if (!count) return 255u;
    /* One draw per fixture. Pause, possession and restarts cannot re-roll. */
    uint32_t random = mini_footballer_seed ^ 0x9e3779b9u;
    random ^= random << 13; random ^= random >> 17; random ^= random << 5;
    mini_footballer_actor = choices[random % count];
    mini_footballer_member = team->member_id[mini_footballer_actor];
  }
  const void *orders = global && mini_footballer_get_orders
      ? mini_footballer_get_orders(global, 0u) : NULL;
  const uint32_t actor = orders && mini_footballer_get_player
      ? mini_footballer_get_player(orders, mini_footballer_member)
      : mini_footballer_actor;
  if (actor >= 11u || (!mini_footballer_use_live_entry && !(team->admitted & (1u << actor))))
    return 255u;
  if (mini_footballer_use_live_entry && !match) return 255u;
  if (match && !match[0x1708u + actor])
    return 255u;
  return actor;
}
/* Exact SetPlayerNo body. All callers retain the native change-history/reset
 * semantics; only the single owned live HOME cursor receives another target. */
static void mini_footballer_store_player(void *cursor, uint32_t player) {
  const uint32_t previous = mini_footballer_read(cursor, 0x20u);
  if (previous != player) {
    mini_footballer_write(cursor, 0x28u, previous);
    mini_footballer_write(cursor, 0x20u, player);
    mini_footballer_write(cursor, 0x3cu, 0u);
  }
}
static uint32_t mini_footballer_home_slot(const void *info) {
  uint32_t slot = 24u;
  for (uint32_t i = 0; i < 24u; ++i) {
    const uint8_t *cursor = (const uint8_t *)info + i * 0xa0u;
    if (cursor[0] != 0u || cursor[6] || cursor[0x0d] ||
        mini_footballer_read(cursor, 0x10u) != 0u) continue;
    /* Ambiguous extra HOME owners must not become additional human actors. */
    if (slot != 24u) return 25u;
    slot = i;
  }
  return slot;
}
static void mini_soccer_footballer_cursor_info_ready(void *info) {
  if (!info) return;
  if (!mini_soccer_footballer_active()) {
    if (info == mini_footballer_last_info && mini_footballer_last_slot < 24u) {
      uint8_t *cursor = (uint8_t *)info + mini_footballer_last_slot * 0xa0u;
      if (cursor[0x6c] == 3u && mini_footballer_read(info,
          0x1508u + mini_footballer_last_slot * 4u) == 3u) {
        cursor[0x6c] = mini_footballer_old_support;
        mini_footballer_write(info, 0x1508u + mini_footballer_last_slot * 4u,
            mini_footballer_old_override);
      }
      mini_footballer_last_info = NULL;
    }
    return;
  }
  const uint32_t slot = mini_footballer_home_slot(info);
  if (slot >= 24u) return;
  const uint32_t player = mini_footballer_resolve();
  /* Initial tmpdb loading may precede the plan/admission mapping. The first
   * native cursor query after that mapping completes this same binding. */
  if (mini_footballer_member == 255u) return;
  uint8_t *cursor = (uint8_t *)info + slot * 0xa0u;
  if (mini_footballer_last_info != info || mini_footballer_last_slot != slot ||
      cursor[0x6c] != 3u ||
      mini_footballer_read(info, 0x1508u + slot * 4u) != 3u) {
    mini_footballer_old_support = cursor[0x6c];
    mini_footballer_old_override = mini_footballer_read(info, 0x1508u + slot * 4u);
    mini_footballer_last_info = info;
    mini_footballer_last_slot = slot;
  }
  cursor[0x6c] = 3u; // Native FIXED, used by AI, set pieces and player camera.
  mini_footballer_write(info, 0x1508u + slot * 4u, 3u);
  mini_footballer_write(cursor, 0x24u, player); // Native fixed/BL player target.
  mini_footballer_store_player(cursor, player);
}
static void mini_footballer_set_player(void *cursor, uint32_t requested) {
  void *info = mini_footballer_live_info();
  if (info) {
    mini_soccer_footballer_cursor_info_ready(info);
    if (mini_soccer_footballer_active() && mini_footballer_member < 40u &&
        mini_footballer_last_info == info && mini_footballer_last_slot < 24u &&
        cursor == (uint8_t *)info + mini_footballer_last_slot * 0xa0u)
      requested = mini_footballer_resolve();
  }
  mini_footballer_store_player(cursor, requested);
}
static uint32_t mini_footballer_change_type(const void *info, uint32_t slot) {
  if (info == mini_footballer_live_info())
    mini_soccer_footballer_cursor_info_ready((void *)info);
  const uint32_t override = mini_footballer_read(info, 0x1508u + slot * 4u);
  if (override != 4u) return override;
  return ((const uint8_t *)info)[(slot < 23u ? slot : 23u) * 0xa0u + 0x6cu];
}
static void mini_footballer_plan_ready(uint32_t side) {
  if (side == 0u && mini_soccer_footballer_active()) {
    mini_footballer_waiting_plan = 0u;
    mini_soccer_footballer_cursor_info_ready(mini_footballer_live_info());
  }
}
/* MatchListener selects Normal or BL after conversion. Seed all three native
 * copies so that its later copy cannot restore the team-wide camera. */
static void mini_soccer_footballer_camera_settings(void *settings) {
  if (!settings || !mini_soccer_footballer_active()) return;
  static const uint8_t blocks[3] = {0u, 6u, 11u};
  for (unsigned i = 0; i < 3u; ++i) {
    uint8_t *camera = (uint8_t *)settings + blocks[i];
    camera[0] = 4u; // Registry PLAYER -> native VerticalCamera plugin ID 8.
    camera[1] = 1u; // Follow the fixed player, not ball ownership.
  }
}

#ifndef PESNX_MINI_FOOTBALLER_HOST_TEST
static int mini_soccer_footballer_install(so_module *module) {
  __atomic_store_n(&mini_footballer_installed, 0u, __ATOMIC_RELEASE);
  mini_soccer_plan_ready_notify = NULL;
#if PES_MINI_SOCCER_EXPERIMENT
  static const struct { const char *name; uint32_t size, hash; } guards[] = {
    {"_ZN5match8registry10CursorData11SetPlayerNoE8PlayerNo", 28u, 0x44525003u},
    {"_ZNK5match8registry10CursorInfo19GetCursorChangeTypeEj", 52u, 0xa184c0a5u},
    {"_ZNK5match8registry14GlobalRegistry12GetOrderInfoE8HomeAway", 36u, 0xbbc209b0u},
    {"_ZNK5match8registry9OrderInfo23GetPlayerNoFromMemberIdE8MemberId", 88u, 0x1ddbb795u},
    {"_ZN5match8registry14SupportSetting15SetCursorChangeENS1_16CursorChangeTypeE", 16u, 0xbd7fe223u},
    {"_ZN5match17CursorManagerImpl19IsChangeInputEnableE8PlayerNohNS_8registry14SupportSetting16CursorChangeTypeENS_10ChangeKindE", 212u, 0x4494b288u},
    {"_ZN5match17CursorManagerImpl12SetCursorSubE8PlayerNoPjhNS_8registry14SupportSetting16CursorChangeTypeEbb", 1952u, 0x4679b2ceu},
    {"_ZN5match13CameraControl15GetCameraTargetEPKNS_8registry9MatchInfoEPKNS1_10CursorInfoE", 264u, 0x2fbe83bcu},
    {"_ZN5match6camera6plugin14VerticalCamera12GetFixTargetEv", 20u, 0x63c8959au},
    {"_ZN5match6camera6plugin14VerticalCamera6UpdateERN4draw15CameraParameterE", 1104u, 0x968feb2du},
    {"_ZN5match6camera6plugin14VerticalCamera20ShotPlayerBallActiveERN4draw15CameraParameterERKNS2_4DATAE", 4476u, 0x99078033u},
    {"_ZN9game_mode75ConvertTmpdbCameraSettingsCameraTypeToMatchRegistryCameraSettingsCameraTypeEN5tmpdb14CameraSettings10CameraTypeE", 32u, 0xfbae5672u}
  };
  uintptr_t entries[4] = {0};
  if (!module || !module->load_base || !module->load_virtbase) goto unavailable;
  for (unsigned i = 0; i < sizeof(guards) / sizeof(guards[0]); ++i) {
    const uintptr_t rx = so_try_find_addr_rx(module, guards[i].name);
    const uintptr_t alias = (uintptr_t)module->load_virtbase;
    if (!rx || rx < alias || guards[i].size > module->load_size ||
        rx - alias > module->load_size - guards[i].size) goto unavailable;
    const uint8_t *body = (const uint8_t *)module->load_base + rx - alias;
    uint32_t hash = 2166136261u;
    for (uint32_t j = 0; j < guards[i].size; ++j)
      hash = (hash ^ body[j]) * 16777619u;
    if (hash != guards[i].hash) goto unavailable;
    if (i < 4u) entries[i] = i < 2u ? (uintptr_t)body : rx;
  }
  /* Both guarded conversion bodies index read-only tables. Bind the actual
   * PLAYER entries too; unchanged instructions alone do not prove the enums. */
  if (0x85d7984u > module->load_size ||
      mini_footballer_read((const void *)module->load_base, 0x85d7980u) != 4u ||
      mini_footballer_read((const void *)module->load_base, 0x81cef60u) != 8u)
    goto unavailable;
  mini_footballer_get_orders = (const void *(*)(const void *, uint32_t))entries[2];
  mini_footballer_get_player = (uint32_t (*)(const void *, uint32_t))entries[3];
  hook_arm64(entries[0], (uintptr_t)mini_footballer_set_player);
  hook_arm64(entries[1], (uintptr_t)mini_footballer_change_type);
  mini_soccer_plan_ready_notify = mini_footballer_plan_ready;
  __atomic_store_n(&mini_footballer_installed, 1u, __ATOMIC_RELEASE);
  scene_runtime_note("mini footballer", "v136 native fixed cursor and PLAYER camera ready");
  return 1;
unavailable:
  scene_runtime_note("mini footballer", "v136 fixed cursor/camera ABI unavailable; mode disabled");
#else
  (void)module;
#endif
  return 0;
}
#endif
