/* Experimental native admission adapter. The engine keeps its 22 actor slots
 * and complete squad records. Only the real match admission flags are reduced;
 * counting, send-offs, collision and substitutions continue to use native data.
 * Include after so_util.h and mini_soccer.h in ue4_hooks.c. */
#include <stddef.h>
#include "mini_soccer_geometry.h"

typedef struct {
  void *parameters;
  uint16_t admitted;
  uint8_t ready;
  uint8_t plan_slot[11];
  uint8_t member_id[11];
} MiniSoccerNativeTeam;

static MiniSoccerNativeTeam mini_soccer_native_teams[2];
static void *mini_soccer_native_match_info;
static void *mini_soccer_native_flow_output;
static uint8_t mini_soccer_incoming_info[22];
static uint8_t mini_soccer_incoming_flow[22];
static uint32_t mini_soccer_info_seen;
static uint32_t mini_soccer_flow_seen;
static int mini_soccer_mapping_failed;
static void *mini_soccer_minimum_environment;
static uint8_t mini_soccer_original_minimum;
static void (*mini_soccer_tmpdb_environment_original)(void *, const void *);
static uint32_t (*mini_soccer_common_member)(const void *, uint32_t);
static uint32_t (*mini_soccer_native_order)(const void *, uint32_t);
static void (*mini_soccer_order_member)(void *, uint32_t, uint32_t);
static void *(*mini_soccer_native_registry)(void);
static uint32_t (*mini_soccer_cursor_is_coach)(const void *, uint32_t);
/* Optional experimental owner notified after the real formation/admission
 * permutation is finalized. Ordinary Mini and host adapters leave this NULL. */
static void (*mini_soccer_plan_ready_notify)(uint32_t);

/* Called at the existing game-thread kickoff boundary, before native setup.
 * Does not dereference pointers retained from the previous match. */
static void mini_soccer_players_prepare_match(void) {
  memset(mini_soccer_native_teams, 0, sizeof(mini_soccer_native_teams));
  mini_soccer_native_match_info = NULL;
  mini_soccer_native_flow_output = NULL;
  mini_soccer_info_seen = 0;
  mini_soccer_flow_seen = 0;
  mini_soccer_mapping_failed = 0;
}

static int mini_soccer_players_setup_failed(void) {
  return mini_soccer_mapping_failed;
}

static uint32_t mini_soccer_player_entry(uint32_t player, uint32_t enabled) {
  enabled &= 1u;
  if (mini_soccer_active() && player < 22u) {
    const MiniSoccerNativeTeam *team = &mini_soccer_native_teams[player / 11u];
    /* Initial registry construction can precede the plan bridge. Do not guess
     * actor identities until the actual member-to-order map is known. The
     * ordinary native entry update filters the flags again before in-play. */
    if (team->ready && !(team->admitted & (1u << (player % 11u))))
      enabled = 0u;
  }
  return enabled;
}

static void mini_soccer_apply_team_admission(unsigned side) {
  const uint16_t admitted = mini_soccer_native_teams[side].admitted;
  for (uint32_t order = 0; order < 11u; ++order) {
    const uint32_t player = side * 11u + order;
    const uint8_t keep = !!(admitted & (1u << order));
    if (mini_soccer_native_match_info && (mini_soccer_info_seen & (1u << player)))
      ((uint8_t *)mini_soccer_native_match_info)[0x1708u + player] =
          keep && mini_soccer_incoming_info[player];
    if (mini_soccer_native_flow_output && (mini_soccer_flow_seen & (1u << player)))
      ((uint8_t *)mini_soccer_native_flow_output)[0x2f00u + player] =
          keep && mini_soccer_incoming_flow[player];
  }
}

/* Equivalent to the bounded native Pre helper: copy its inverse formation
 * mapping and reserve order. Capture the actual actor permutation afterwards.
 * A formation slot is not necessarily the same number as a live actor order. */
static void mini_soccer_plan_to_team_pre(void *orders, void *team_ai,
                                         const void *plan, uint32_t side) {
  if (side > 1u)
    return;
  if (!orders || !team_ai || !plan) {
    if (mini_soccer_active()) {
      memset(&mini_soccer_native_teams[side], 0, sizeof(mini_soccer_native_teams[side]));
      mini_soccer_native_teams[side].ready = 1;
      mini_soccer_mapping_failed = 1;
      mini_soccer_apply_team_admission(side);
    }
    return;
  }
  const uint8_t *common = (const uint8_t *)plan + 0x14u + side * 0x218u;
  uint8_t slots[11], members[11];
  memset(slots, 0xff, sizeof(slots));
  memset(members, 0xff, sizeof(members));
  uint16_t seen = 0, admitted = 0;
  for (uint32_t slot = 0; slot < 11u; ++slot) {
    const uint32_t member = mini_soccer_common_member(common, slot);
    const uint32_t order = mini_soccer_native_order(orders, member);
    if (order < 11u) {
      ((uint8_t *)team_ai)[0xa284u + order] = (uint8_t)slot;
      if (!(seen & (1u << order))) {
        seen |= (uint16_t)(1u << order);
        slots[order] = (uint8_t)slot;
        members[order] = (uint8_t)member;
        if (mini_soccer_plan_slot_enabled(slot))
          admitted |= (uint16_t)(1u << order);
      }
    }
  }
  for (uint32_t order = 11; order < 40u; ++order)
    mini_soccer_order_member(orders, order,
        mini_soccer_common_member(common, order));
  MiniSoccerNativeTeam *team = &mini_soccer_native_teams[side];
  team->ready = 0;
  if (mini_soccer_active()) {
    /* A malformed identity map cannot admit eleven actors into a mini pitch.
     * Withhold this side: native minimum-player rules terminate the setup.
     * The caller can surface setup_failed rather than entering play. */
    if (seen != 0x7ffu) {
      admitted = 0;
      mini_soccer_mapping_failed = 1;
    }
    team->parameters = seen == 0x7ffu ? (uint8_t *)team_ai + 0x8e08u : NULL;
    team->admitted = admitted;
    memcpy(team->plan_slot, slots, sizeof(slots));
    memcpy(team->member_id, members, sizeof(members));
    team->ready = 1;
    /* Native initial setup writes MatchInfo before importing the match plan.
     * Filter that already-populated side now, before any kickoff can run. */
    mini_soccer_apply_team_admission(side);
    if (mini_soccer_plan_ready_notify) mini_soccer_plan_ready_notify(side);
  }
}

static int mini_soccer_team_plan_slot(const void *parameters, uint32_t order) {
  if (!mini_soccer_active() || !parameters || order >= 11u)
    return -1;
  for (unsigned side = 0; side < 2u; ++side) {
    const MiniSoccerNativeTeam *team = &mini_soccer_native_teams[side];
    if (team->ready && team->parameters == parameters)
      return team->plan_slot[order];
  }
  return -1;
}

/* Resolve the edited formation through the same identity map as admission.
 * The three animation states share a shape; attack/defence plans stay distinct. */
static int mini_soccer_team_plan_position(const void *parameters, uint32_t order,
    uint32_t tactics, uint32_t *role, float position[3]) {
  const int slot = mini_soccer_team_plan_slot(parameters, order);
  if (slot < 0) return 0;
  for (unsigned side = 0; side < 2u; ++side)
    if (mini_soccer_native_teams[side].parameters == parameters)
      return mini_soccer_plan_get(side, tactics, (uint32_t)slot, role, position);
  return 0;
}

static void mini_soccer_team_set_tmp_role(void *parameters, int32_t order,
    uint32_t role, int32_t formation, uint32_t tactics) {
  if (!parameters)
    return;
  if (tactics == 3u)
    memcpy(&tactics, parameters, sizeof(tactics));
  if (formation < 0 || formation > 2 || order < 0 || order > 10 || role > 12u || tactics > 2u)
    return;
  mini_soccer_team_plan_position(parameters, (uint32_t)order, tactics, &role, NULL);
  /* Native enum callers are nonnegative; reject malformed negative inputs. */
  uint8_t *target = (uint8_t *)parameters + 0x8c8u + tactics * 0x84u +
      (ptrdiff_t)order * 12 + (uint32_t)formation * 4u;
  memcpy(target, &role, sizeof(role));
}

static void mini_soccer_team_set_tmp_position(void *parameters, int32_t order,
    const float *position, int32_t formation, uint32_t tactics) {
  if (!parameters || !position)
    return;
  if (tactics == 3u)
    memcpy(&tactics, parameters, sizeof(tactics));
  if (formation < 0 || formation > 2 || order < 0 || order > 10 || tactics > 2u)
    return;
  float shape[3];
  if (mini_soccer_team_plan_position(parameters, (uint32_t)order, tactics, NULL, shape))
    position = shape;
  uint8_t *target = (uint8_t *)parameters + 0xa54u + tactics * 0x18cu +
      (ptrdiff_t)order * 36 + (uint32_t)formation * 12u;
  if ((const void *)target != (const void *)position)
    memcpy(target, position, sizeof(shape));
}

static const MiniSoccerNativeTeam *mini_soccer_team_parameters(const void *parameters) {
  if (!mini_soccer_active() || !parameters)
    return NULL;
  for (unsigned side = 0; side < 2u; ++side) {
    const MiniSoccerNativeTeam *team = &mini_soccer_native_teams[side];
    if (team->ready && team->parameters == parameters)
      return team;
  }
  return NULL;
}

static int mini_soccer_member_available(const MiniSoccerNativeTeam *team,
                                         unsigned order) {
  if (!(team->admitted & (1u << order)))
    return 0;
  const unsigned side = (unsigned)(team - mini_soccer_native_teams);
  const unsigned player = side * 11u + order;
  return !mini_soccer_native_match_info || !(mini_soccer_info_seen & (1u << player)) ||
      ((const uint8_t *)mini_soccer_native_match_info)[0x1708u + player] != 0;
}

/* Keep a selected taker/captain when admitted. Otherwise choose a real active
 * outfield member, preferring the forward, and use the keeper only as a last
 * resort. No excluded actor can be recalled for an assigned restart. */
static uint32_t mini_soccer_active_member(const MiniSoccerNativeTeam *team,
                                          uint32_t member, int allow_fallback) {
  for (unsigned order = 0; order < 11u; ++order)
    if (team->member_id[order] == member && mini_soccer_member_available(team, order))
      return member;
  if (allow_fallback)
    for (int slot = 10; slot >= 0; --slot)
      for (unsigned order = 0; order < 11u; ++order)
        if (team->plan_slot[order] == (unsigned)slot && mini_soccer_member_available(team, order))
          return team->member_id[order];
  return 255u;
}

static void mini_soccer_team_set_captain(void *parameters, uint32_t member) {
  if (!parameters || (member >= 40u && member != 255u))
    return;
  const MiniSoccerNativeTeam *team = mini_soccer_team_parameters(parameters);
  if (team)
    member = mini_soccer_active_member(team, member, 1);
  memcpy((uint8_t *)parameters + 0x1438u, &member, sizeof(member));
}

static void mini_soccer_team_set_kicker(void *parameters, uint32_t member,
                                       uint32_t kind) {
  if (!parameters || kind > 5u || (member >= 40u && member != 255u))
    return;
  const MiniSoccerNativeTeam *team = mini_soccer_team_parameters(parameters);
  if (team)
    member = mini_soccer_active_member(team, member, 1);
  memcpy((uint8_t *)parameters + 0x143cu + kind * 4u, &member, sizeof(member));
}

static void mini_soccer_team_set_overlap(void *parameters, int32_t number,
                                        uint32_t member) {
  if (!parameters || number < 0 || number > 2 || (member >= 40u && member != 255u))
    return;
  const MiniSoccerNativeTeam *team = mini_soccer_team_parameters(parameters);
  if (team)
    member = mini_soccer_active_member(team, member, 0);
  memcpy((uint8_t *)parameters + 0x1454u + (unsigned)number * 4u, &member, sizeof(member));
}

static void mini_soccer_team_set_auto_member(void *parameters, uint32_t mode) {
  if (!parameters || mode > 3u)
    return;
  if (mini_soccer_team_parameters(parameters))
    mode = 0;
  memcpy((uint8_t *)parameters + 0x1460u, &mode, sizeof(mode));
}

/* COM teams bypass TeamParameter's user-coach setting. Preserve the supported
 * getter's two native paths outside the experiment, and disable both here. */
static uint32_t mini_soccer_auto_member_mode(const void *change) {
  if (mini_soccer_active() || !change)
    return 0;
  const uint8_t *registry = mini_soccer_native_registry();
  const void *cursor = NULL;
  const uint8_t *team_ai = NULL;
  uint32_t side, mode;
  if (!registry)
    return 0;
  memcpy(&cursor, registry + 0x310u, sizeof(cursor));
  memcpy(&side, (const uint8_t *)change + 8u, sizeof(side));
  memcpy(&team_ai, (const uint8_t *)change + 0x370u, sizeof(team_ai));
  if (!cursor || !team_ai)
    return 0;
  if (mini_soccer_cursor_is_coach(cursor, side) & 1u) {
    memcpy(&mode, team_ai + 0x8e08u + 0x1460u, sizeof(mode));
    return mode;
  }
  const uint8_t setting = team_ai[0xa290u];
  return setting == 0u ? 1u : setting == 1u ? 2u : 3u;
}

static void mini_soccer_match_info_set_entry(void *info, uint32_t player,
                                             uint32_t enabled) {
  if (!info || player >= 22u)
    return;
  if (mini_soccer_active()) {
    if (mini_soccer_native_match_info != info)
      mini_soccer_info_seen = 0;
    mini_soccer_native_match_info = info;
    mini_soccer_incoming_info[player] = (uint8_t)(enabled & 1u);
    mini_soccer_info_seen |= 1u << player;
  }
  ((uint8_t *)info)[0x1708u + player] =
      (uint8_t)mini_soccer_player_entry(player, enabled);
}

static void mini_soccer_flow_output_set_entry(void *output, uint32_t player,
                                              uint32_t enabled) {
  if (!output || player >= 22u)
    return;
  if (mini_soccer_active()) {
    if (mini_soccer_native_flow_output != output)
      mini_soccer_flow_seen = 0;
    mini_soccer_native_flow_output = output;
    mini_soccer_incoming_flow[player] = (uint8_t)(enabled & 1u);
    mini_soccer_flow_seen |= 1u << player;
  }
  ((uint8_t *)output)[0x2f00u + player] =
      (uint8_t)mini_soccer_player_entry(player, enabled);
}

/* The supported SetMatchEnvFromCommon maps precisely these three bytes. This
 * replacement preserves that mapping, including invalid enum normalization.
 * native_weather.inc's direct binding safely calls this entry too; there is no
 * call back to a patched original and no shared native registry mutation. */
static void mini_soccer_match_env_from_common(void *environment,
    uint8_t weather, uint8_t night, uint8_t season) {
  if (!environment)
    return;
  uint8_t *env = (uint8_t *)environment;
  env[0x12] = weather == 2u ? 2u : (weather == 1u ? 1u : 0u);
  env[0x11] = night == 1u;
  env[0x10] = season == 1u;
  if (mini_soccer_active()) {
    if (mini_soccer_minimum_environment != environment || env[0x17] != 4u)
      mini_soccer_original_minimum = env[0x17];
    mini_soccer_minimum_environment = environment;
    env[0x17] = 4u;
  } else if (mini_soccer_minimum_environment == environment) {
    if (env[0x17] == 4u)
      env[0x17] = mini_soccer_original_minimum;
    mini_soccer_minimum_environment = NULL;
  }
}

/* The native fixture initializer enables offside for both sides at +0x6e/f.
 * Judge::GetOffsidePlayerNo checks these flags before inspecting either team's
 * candidates. Keep the native initializer intact, then disable only these two
 * rules in Mini Soccer; fouls, cards and all other environment data survive. */
static void mini_soccer_match_env_from_tmpdb(void *environment, const void *match) {
  if (mini_soccer_tmpdb_environment_original)
    mini_soccer_tmpdb_environment_original(environment, match);
  if (environment && mini_soccer_active()) {
    uint8_t *env = (uint8_t *)environment;
    env[0x6e] = env[0x6f] = 0u;
    if (mini_story_knockout_active()) {
      // MatchEnv receives IsEx and IsPk at these offsets in the guarded copy.
      // Apply the cup rules here too, after the native setup and weather layer.
      env[0x66] = 0u;
      env[0x67] = 1u;
    }
  }
}

/* Installation runs before so_finalize. Guard the RW backing bytes, not the
 * not-yet-finalized RX alias. Check every dependency before installing any
 * hook, so an unknown runtime leaves the experimental menu unavailable. */
static void mini_soccer_players_install(so_module *module) {
  mini_soccer_set_capability(MINI_SOCCER_CAP_PLAYERS, 0);
#if PES_MINI_SOCCER_EXPERIMENT
  static const struct {
    const char *name;
    uint32_t size, hash;
  } guards[] = {
    {"_ZN5match8registry9MatchInfo8SetEntryE8PlayerNob", 28u, 0x5a1cab62u},
    {"_ZN5match10FlowOutput8SetEntryE8PlayerNob", 28u, 0xaa4705c6u},
    {"_ZN9game_mode21SetMatchEnvFromCommonEPN5match8registry8MatchEnvEhhh",
      60u, 0x6068cb1eu},
    {"_ZN9game_mode30SetMatchPlanToTeamParameterPreEPN5match8registry9OrderInfoEPNS1_10TeamAIInfoEPKN9matchPlan4DataE8HomeAway", 636u, 0xe475f002u},
    {"_ZN5match5input13TeamParameter10SetTmpRoleE7OrderNo8PositionNS0_13FormationTypeENS0_19TeamTacticsPlanKindE", 72u, 0xbf486c20u},
    {"_ZN5match5input13TeamParameter14SetTmpPositionE7OrderNoRKN4math7Vector3ENS0_13FormationTypeENS0_19TeamTacticsPlanKindE", 136u, 0x0a7dec6au},
    {"_ZN5match5input13TeamParameter10SetCaptainE8MemberId", 28u, 0x72f53473u},
    {"_ZN5match5input13TeamParameter9SetKickerE8MemberId12FreeKickKind", 40u, 0x70eca06bu},
    {"_ZN5match5input13TeamParameter19SetDfOverlapSetplayENS1_15DfOverlapNumberE8MemberId", 40u, 0x9125b27fu},
    {"_ZN5match5input13TeamParameter19SetAutoMemberChangeENS1_16AutoMemberChangeE", 16u, 0x8030e0dfu},
    {"_ZN5match2ai16TeamMemberChange19GetAutoMemberChangeEv", 92u, 0xa1c4a3b3u},
    {"_ZNK9matchPlan14CommonDataInfo11GetMemberIdE7OrderNo", 28u, 0xb7351cd0u},
    {"_ZNK5match8registry9OrderInfo22GetOrderNoFromMemberIdE8MemberId", 52u, 0x8c423956u},
    {"_ZN5match8registry9OrderInfo11SetMemberIdEj8MemberId", 40u, 0x0139723bu},
    {"_ZN5match8registry14GlobalRegistry19GetInstanceForRetryEv", 16u, 0xe64bd888u},
    {"_ZNK5match8registry10CursorInfo15IsUserCoachTeamE8HomeAway", 148u, 0xf4f5e21du},
    {"_ZN5match8registry8MatchEnvC1Ev", 256u, 0x25a52814u},
    {"_ZNK5match8registry9MatchInfo11GetEntryNumE8HomeAway", 372u, 0xeee78c66u},
    {"_ZN5match4Flow14ExecEntryCheckEPKN5cobra4game7ContextE", 3660u, 0x645c0515u},
    {"_ZN9game_mode30SetMatchPlanToTeamParameterNowEPPKN5match8registry9OrderInfoEPNS1_10TeamAIInfoEPKNS1_9FieldInfoEPNS1_25ConceptArrangeReleaseInfoEPKN9matchPlan4DataEPKNS_12CheckControlE8HomeAwaybbjb", 5004u, 0x7618d501u},
    {"_ZN5match5input13TeamParameter24ReflectTmpToOrdinaryDataEv", 472u, 0xe0c9e069u},
    {"_ZNK5match5input13TeamParameter19GetAutoMemberChangeEv", 8u, 0x2c7ccc66u},
    {"_ZN9game_mode31SetTmpdbMatchToRegistryMatchEnvEPN5match8registry8MatchEnvERKN5tmpdb5MatchE", 336u, 0xd544e918u},
    {"_ZN5match2ai5Judge18GetOffsidePlayerNoEv", 964u, 0x8f533a9eu},
    {"_ZN5match2ai5Judge12JudgeOffsideEv", 140u, 0xedf13c7eu}
  };
  uintptr_t entries[11] = {0}, helpers[5] = {0};
  uintptr_t tmpdb_environment = 0;
  if (!module || !module->load_base || !module->load_virtbase)
    goto unavailable;
  for (unsigned i = 0; i < sizeof(guards) / sizeof(guards[0]); ++i) {
    const uintptr_t rx = so_try_find_addr_rx(module, guards[i].name);
    const uintptr_t alias = (uintptr_t)module->load_virtbase;
    const size_t bytes = guards[i].size;
    if (!rx || rx < alias || bytes > module->load_size ||
        rx - alias > module->load_size - bytes)
      goto unavailable;
    const uintptr_t backing = (uintptr_t)module->load_base + (rx - alias);
    const uint8_t *body = (const uint8_t *)backing;
    uint32_t hash = 2166136261u;
    for (size_t j = 0; j < bytes; ++j)
      hash = (hash ^ body[j]) * 16777619u;
    if (hash != guards[i].hash)
      goto unavailable;
    if (i < 11u)
      entries[i] = backing;
    else if (i < 16u)
      helpers[i - 11u] = rx;
    else if (i == 22u)
      tmpdb_environment = rx;
  }
  /* Weather installs first and owns this same fixture PLT. Compose its exact
   * wrapper after validating the untouched native bodies above. Calling the
   * native body directly here would discard weather; rejecting our own detour
   * would disable admission for both COM and P2. Unknown detours still fail. */
  const size_t env_plt = 0x387b510u;
  if (env_plt > module->load_size || 16u > module->load_size - env_plt)
    goto unavailable;
  const uint8_t *plt = (const uint8_t *)module->load_base + env_plt;
  uint32_t plt_hash = 2166136261u;
  for (unsigned i = 0; i < 16u; ++i) plt_hash = (plt_hash ^ plt[i]) * 16777619u;
  if (!tmpdb_environment) goto unavailable;
  if (plt_hash != 0xc98bd160u) {
    if (!weather_environment_hook_owned(plt, tmpdb_environment)) goto unavailable;
    mini_soccer_tmpdb_environment_original = weather_apply_native;
  } else {
    mini_soccer_tmpdb_environment_original = (void (*)(void *, const void *))tmpdb_environment;
  }
  mini_soccer_common_member = (uint32_t (*)(const void *, uint32_t))helpers[0];
  mini_soccer_native_order = (uint32_t (*)(const void *, uint32_t))helpers[1];
  mini_soccer_order_member = (void (*)(void *, uint32_t, uint32_t))helpers[2];
  mini_soccer_native_registry = (void *(*)(void))helpers[3];
  mini_soccer_cursor_is_coach = (uint32_t (*)(const void *, uint32_t))helpers[4];
  hook_arm64(entries[0], (uintptr_t)&mini_soccer_match_info_set_entry);
  hook_arm64(entries[1], (uintptr_t)&mini_soccer_flow_output_set_entry);
  hook_arm64(entries[2], (uintptr_t)&mini_soccer_match_env_from_common);
  hook_arm64(entries[3], (uintptr_t)&mini_soccer_plan_to_team_pre);
  hook_arm64(entries[4], (uintptr_t)&mini_soccer_team_set_tmp_role);
  hook_arm64(entries[5], (uintptr_t)&mini_soccer_team_set_tmp_position);
  hook_arm64(entries[6], (uintptr_t)&mini_soccer_team_set_captain);
  hook_arm64(entries[7], (uintptr_t)&mini_soccer_team_set_kicker);
  hook_arm64(entries[8], (uintptr_t)&mini_soccer_team_set_overlap);
  hook_arm64(entries[9], (uintptr_t)&mini_soccer_team_set_auto_member);
  hook_arm64(entries[10], (uintptr_t)&mini_soccer_auto_member_mode);
  hook_arm64((uintptr_t)module->load_base + env_plt,
      (uintptr_t)&mini_soccer_match_env_from_tmpdb);
  mini_soccer_set_capability(MINI_SOCCER_CAP_PLAYERS, 1);
  scene_runtime_note("mini soccer",
      "v135 admission guards passed; native weather composed; seven actors; minimum four; no offside");
  return;
unavailable:
  scene_runtime_note("mini soccer",
      "v127 admission ABI unavailable; experiment disabled");
#else
  (void)module;
#endif
}
