/* Mini Soccer restart destinations and goalkeeper preparation. These are native
 * formation / standby targets, never per-frame actor transforms. The regular
 * engine still owns movement, ball, animation contact adjustment and restart.
 * Include after mini_soccer.h / so_util.h in the experimental hook build. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mini_soccer_geometry.h"

static void *(*mini_setpiece_registry)(void);
static void *(*mini_setpiece_team_ai)(const void *, uint32_t);
static void (*mini_setpiece_corner_original)(void *, const void *, void *, MiniSoccerVector *);
static void (*mini_setpiece_adjust_original)(void *, uint32_t, const void *);
static void (*mini_setpiece_goalkick_original)(void *, const void *, void *, MiniSoccerVector *);
static MiniSoccerVector (*mini_setpiece_restart_original)(uint32_t, const float *,
    const MiniSoccerVector *, uint32_t);
static MiniSoccerVector (*mini_setpiece_restart_phase_original)(uint32_t,
    const float *, uint32_t, uint32_t);

static uint32_t mini_setpiece_u32(const void *p, size_t offset) {
  uint32_t value;
  memcpy(&value, (const uint8_t *)p + offset, sizeof(value));
  return value;
}
static float mini_setpiece_float(const void *p, size_t offset) {
  float value;
  memcpy(&value, (const uint8_t *)p + offset, sizeof(value));
  return value;
}
static void *mini_setpiece_pointer(const void *p, size_t offset) {
  void *value;
  memcpy(&value, (const uint8_t *)p + offset, sizeof(value));
  return value;
}
static unsigned mini_setpiece_box_count(unsigned available) {
  /* At least one player remains behind the receivers, even after a send-off.
   * `available` already excludes the keeper and the corner taker. */
  return available > 2u ? 2u : available > 1u ? 1u : 0u;
}

static int mini_setpiece_compact_field(const float *field) {
  return field && field[0] > MINI_SOCCER_HALF_LENGTH_M - 0.1f &&
      field[0] < MINI_SOCCER_HALF_LENGTH_M + 0.1f &&
      field[1] > MINI_SOCCER_HALF_WIDTH_M - 0.1f &&
      field[1] < MINI_SOCCER_HALF_WIDTH_M + 0.1f;
}

/* Move the native restart destination forward before the judge publishes it.
 * A 7.25 m goal-line clearance leaves the full native run-up intact. In the
 * supported compact pitch this lies inside the 8.75 m penalty-area depth.
 * No shared FieldInfo, actor transform, animation timing or live ball is
 * rewritten; the regular restart flow places ball and keeper together. */
#define MINI_GOALKICK_BALL_DEPTH_M 7.25f
static MiniSoccerVector mini_setpiece_goal_ball(uint32_t kind, const float *field,
    MiniSoccerVector point) {
  if (!mini_soccer_active() || kind != 3u || !mini_setpiece_compact_field(field))
    return point;
  const float target = field[0] - MINI_GOALKICK_BALL_DEPTH_M;
  const float absolute_x = point.x < 0.0f ? -point.x : point.x;
  if (!(field[6] > 0.0f && target > field[6] + 0.25f &&
        field[4] > target && field[4] < field[0] &&
        absolute_x > target && absolute_x < field[0] &&
        point.y >= -0.5f && point.y <= 0.5f &&
        point.z >= -field[1] && point.z <= field[1])) return point;
  point.x = point.x < 0.0f ? -target : target;
  return point;
}

static MiniSoccerVector mini_setpiece_restart(uint32_t kind, const float *field,
    const MiniSoccerVector *point, uint32_t player) {
  return mini_setpiece_goal_ball(kind, field,
      mini_setpiece_restart_original(kind, field, point, player));
}

static MiniSoccerVector mini_setpiece_restart_phase(uint32_t kind, const float *field,
    uint32_t phase, uint32_t side) {
  return mini_setpiece_goal_ball(kind, field,
      mini_setpiece_restart_phase_original(kind, field, phase, side));
}

/* Goal-kick destinations use all five admitted outfield roles. Native long
 * goal-kick positioning blends toward absolute 11v11 X constants, while its
 * short branch contains fixed metre offsets. Keep both choices available but
 * give their preparation the same compact support and defending block. */
static int mini_setpiece_goalkick_targets(const void *match, const void *ai,
    const float *field, uint32_t side, uint32_t taker, MiniSoccerVector positions[11]) {
  if (!mini_soccer_active() || !match || !ai || !positions || side > 1u ||
      !mini_setpiece_compact_field(field)) return 0;
  const uint32_t status = mini_setpiece_u32(match, 0x116cu);
  const uint32_t owner = mini_setpiece_u32(match, 0x1518u);
  if ((status != 2u && status != 3u) ||
      mini_setpiece_u32(match, 0x1514u) != 3u || owner > 1u) return 0;
  const int direction = ((const int8_t *)ai)[0x254u];
  if (direction != 1 && direction != -1) return 0;
  const uint8_t *entries = (const uint8_t *)match + 0x1708u;
  if (taker >= 22u || taker / 11u != owner || !entries[taker]) return 0;
  uint8_t orders[MINI_SOCCER_PLAYERS_PER_SIDE - 1u];
  unsigned count = 0, total = 0, keepers = 0;
  for (unsigned order = 0; order < 11u; ++order) {
    const unsigned player = side * 11u + order;
    if (!entries[player]) continue;
    ++total;
    if (mini_setpiece_u32(ai, 0x4c00u + order * 4u) == 0u) { ++keepers; continue; }
    if (player == taker) continue;
    if (count == sizeof(orders)) return 0;
    orders[count++] = (uint8_t)order;
  }
  if (total < 4u || total > MINI_SOCCER_PLAYERS_PER_SIDE || keepers != 1u || !count) return 0;
  for (unsigned i = 1; i < count; ++i) {
    const uint8_t order = orders[i];
    const uint32_t role = mini_setpiece_u32(ai, 0x4c00u + order * 4u);
    unsigned j = i;
    while (j && mini_setpiece_u32(ai, 0x4c00u + orders[j - 1u] * 4u) > role) {
      orders[j] = orders[j - 1u]; --j;
    }
    orders[j] = order;
  }
  for (unsigned i = 0; i < count; ++i) {
    float x, z;
    if (i + 1u == count) { // Keep an outlet after an injury or dismissal.
      x = owner == side ? 0.48f : 0.50f; z = 0.0f;
    } else if (i < 2u) {
      x = owner == side ? -0.40f : -0.10f; z = i ? 0.52f : -0.52f;
    } else {
      const unsigned midfielders = count - 3u;
      z = midfielders > 1u ? -0.48f + 0.96f * (float)(i - 2u) / (float)(midfielders - 1u) : 0.0f;
      x = owner == side ? -0.02f : (z == 0.0f ? 0.14f : 0.26f);
    }
    positions[orders[i]] = (MiniSoccerVector){field[0] * x, 0.0f, field[1] * z};
  }
  return 1;
}

/* Bounded equivalent of Team::SetOffencePlayerNumCornerKick. The native rule
 * selects 4/5/6 regardless of admission; in 7v7 that consumes every available
 * outfield player. Only this experiment uses the actual available count. */
static void mini_setpiece_offence_count(void *team) {
  if (!team || !mini_setpiece_registry || !mini_setpiece_team_ai) return;
  void *registry = mini_setpiece_registry();
  const uint32_t side = mini_setpiece_u32(team, 8u);
  if (!registry || side > 1u) return;
  const uint8_t *ai = mini_setpiece_team_ai(registry, side);
  uint8_t *writer = mini_setpiece_pointer(team, 0x6c78u);
  if (!ai || !writer) return;
  unsigned count = ai[0xb8a4u] == 0u ? 4u : ai[0xb8a4u] == 1u ? 5u : 6u;
  const uint8_t *match = mini_setpiece_pointer(registry, 0x4f0u);
  if (mini_soccer_active() && match) {
    const uint32_t taker = mini_setpiece_u32(match, 0x16fcu);
    unsigned available = 0;
    for (unsigned order = 0; order < 11u; ++order) {
      const unsigned player = side * 11u + order;
      if (match[0x1708u + player] && player != taker &&
          mini_setpiece_u32(ai, 0x4c00u + order * 4u) != 0u)
        ++available;
    }
    if ((taker >= 22u || taker / 11u != side || !match[0x1708u + taker]) && available)
      --available; /* Taker selection can follow this native team update. */
    count = mini_setpiece_box_count(available);
  }
  writer[0x6d0u] = (uint8_t)count;
}

/* Build the compact corner shape in the team's native local coordinate
 * system: own goal is negative X, and Z follows its current attack direction.
 * Both initial placement and pre-kick AI adjustment use this exact policy.
 * No pointers or player assignments survive a call / fixture / halftime. */
static int mini_setpiece_targets(const void *match, const void *ai,
    const void *formation, const float *field, uint32_t side, uint32_t taker,
    MiniSoccerVector positions[11]) {
  if (!mini_soccer_active() || !match || !ai || !field || !positions || side > 1u)
    return 0;
  const uint32_t status = mini_setpiece_u32(match, 0x116cu);
  const uint32_t owner = mini_setpiece_u32(match, 0x1518u);
  if ((status != 2u && status != 3u) ||
      mini_setpiece_u32(match, 0x1514u) != 4u || owner > 1u)
    return 0;
  const int direction = ((const int8_t *)ai)[0x254u];
  if (direction != 1 && direction != -1) return 0;
  const float length = field[0], width = field[1];
  /* Validate the compact field contract, including NaN, before writing. */
  if (!(length > MINI_SOCCER_HALF_LENGTH_M - 0.1f &&
        length < MINI_SOCCER_HALF_LENGTH_M + 0.1f &&
        width > MINI_SOCCER_HALF_WIDTH_M - 0.1f &&
        width < MINI_SOCCER_HALF_WIDTH_M + 0.1f)) return 0;
  const float ball_z = mini_setpiece_float(match, 0x1524u);
  if (!(ball_z >= -width - 2.0f && ball_z <= width + 2.0f)) return 0;
  const float near = ball_z * (float)direction < 0.0f ? -1.0f : 1.0f;
  const uint8_t *entries = (const uint8_t *)match + 0x1708u;
  uint8_t orders[MINI_SOCCER_PLAYERS_PER_SIDE - 1u];
  unsigned total = 0, keepers = 0, available = 0;
  uint16_t candidates = 0;
  for (unsigned order = 0; order < 11u; ++order) {
    const unsigned player = side * 11u + order;
    if (!entries[player]) continue;
    ++total;
    if (mini_setpiece_u32(ai, 0x4c00u + order * 4u) == 0u) {
      ++keepers;
      continue;
    }
    if (owner == side && player == taker) continue;
    if (available >= sizeof(orders)) return 0;
    orders[available++] = (uint8_t)order;
    candidates |= (uint16_t)(1u << order);
  }
  if (total < 4u || total > MINI_SOCCER_PLAYERS_PER_SIDE || keepers != 1u || !available) return 0;
  if (owner == side && (taker >= 22u || taker / 11u != side || !entries[taker]))
    return 0;

  /* Stable role order leaves defenders in cover and the forward as an outlet.
   * Native order is a tie-breaker, not an assumption about goalkeeper identity. */
  for (unsigned i = 1; i < available; ++i) {
    const uint8_t order = orders[i];
    const uint32_t role = mini_setpiece_u32(ai, 0x4c00u + order * 4u);
    unsigned j = i;
    while (j && mini_setpiece_u32(ai, 0x4c00u + orders[j - 1u] * 4u) > role) {
      orders[j] = orders[j - 1u];
      --j;
    }
    orders[j] = order;
  }
  if (owner == side) {
    const unsigned wanted = mini_setpiece_box_count(available);
    uint8_t runners[2];
    unsigned runners_count = 0;
    /* Respect the native heading/overlap selection, but discard excluded,
     * duplicate and sentinel slots rather than treating them as live actors. */
    if (formation) {
      for (unsigned i = 0; i < 11u && runners_count < wanted; ++i) {
        const uint32_t order = mini_setpiece_u32(formation, 0x7c94u + i * 4u);
        if (order < 11u && (candidates & (1u << order))) {
          runners[runners_count++] = (uint8_t)order;
          candidates &= (uint16_t)~(1u << order);
        }
      }
    }
    for (unsigned i = available; i && runners_count < wanted;) {
      const uint8_t order = orders[--i];
      if (candidates & (1u << order)) {
        runners[runners_count++] = order;
        candidates &= (uint16_t)~(1u << order);
      }
    }
    for (unsigned i = 0; i < runners_count; ++i) {
      positions[runners[i]] = (MiniSoccerVector){
        length * (i ? 0.66f : 0.77f), 0.0f,
        width * near * (i ? -0.20f : 0.14f)
      };
    }
    unsigned support = 0;
    for (unsigned i = 0; i < available; ++i) {
      const uint8_t order = orders[i];
      if (!(candidates & (1u << order))) continue;
      /* First remaining (lowest-role) player covers the halfway area. */
      positions[order] = support == 0u
        ? (MiniSoccerVector){-length * 0.10f, 0.0f, -near * width * 0.20f}
        : support == 1u
        ? (MiniSoccerVector){length * 0.48f, 0.0f, near * width * 0.45f}
        : (MiniSoccerVector){length * 0.20f, 0.0f, -near * width * 0.48f};
      ++support;
    }
  } else {
    /* Two box defenders, cutback cover, edge cover and a counter outlet.
     * After a dismissal, retain the most important defensive jobs first. */
    static const float x[5] = {-0.75f, -0.64f, -0.80f, -0.47f, -0.05f};
    static const float z[5] = {0.14f, -0.20f, 0.45f, -0.44f, -0.23f};
    for (unsigned i = 0; i < available; ++i)
      positions[orders[i]] = (MiniSoccerVector){length * x[i], 0.0f, near * width * z[i]};
  }
  return 1;
}

static void mini_setpiece_corner(void *self, const void *input, void *formation,
                                  MiniSoccerVector *positions) {
  mini_setpiece_corner_original(self, input, formation, positions);
  if (!mini_soccer_active() || !self || !input) return;
  const void *match = mini_setpiece_pointer(input, 0x28u);
  if (!match) return;
  uint32_t taker = mini_setpiece_u32(match, 0x16fcu);
  const uint32_t local_taker = mini_setpiece_u32(self, 0x228u);
  if (local_taker < 22u && local_taker / 11u == mini_setpiece_u32(match, 0x1518u) &&
      ((const uint8_t *)match)[0x1708u + local_taker])
    taker = local_taker;
  mini_setpiece_targets(match, mini_setpiece_pointer(input, 0x10u), formation,
      mini_setpiece_pointer(input, 0u), mini_setpiece_u32(input, 0x110u), taker, positions);
}

static void mini_setpiece_goalkick(void *self, const void *input, void *formation,
                                  MiniSoccerVector *positions) {
  mini_setpiece_goalkick_original(self, input, formation, positions);
  if (!mini_soccer_active() || !self || !input) return;
  const void *match = mini_setpiece_pointer(input, 0x28u);
  if (!match) return;
  uint32_t taker = mini_setpiece_u32(match, 0x16fcu);
  const uint32_t local_taker = mini_setpiece_u32(self, 0x228u);
  const uint32_t owner = mini_setpiece_u32(match, 0x1518u);
  const int current_valid = taker < 22u && taker / 11u == owner &&
      ((const uint8_t *)match)[0x1708u + taker];
  if (!current_valid && local_taker < 22u && local_taker / 11u == owner &&
      ((const uint8_t *)match)[0x1708u + local_taker])
    taker = local_taker;
  mini_setpiece_goalkick_targets(match, mini_setpiece_pointer(input, 0x10u),
      mini_setpiece_pointer(input, 0u), mini_setpiece_u32(input, 0x110u), taker, positions);
}

static void mini_setpiece_adjust(void *self, uint32_t kind, const void *constants) {
  mini_setpiece_adjust_original(self, kind, constants);
  if (!mini_soccer_active() || !self || kind > 1u || !mini_setpiece_registry ||
      !mini_setpiece_team_ai) return;
  const void *registry = mini_setpiece_registry();
  if (!registry) return;
  const void *match = mini_setpiece_pointer(registry, 0x4f0u);
  void *formation = mini_setpiece_pointer(self, 0xba8u);
  const uint32_t side = mini_setpiece_u32(self, 0u);
  if (!match || !formation || side > 1u) return;
  uint32_t taker = mini_setpiece_u32(match, 0x16fcu);
  const uint32_t local_taker = mini_setpiece_u32(self, 0x228u);
  const uint32_t owner = mini_setpiece_u32(match, 0x1518u);
  const int current_valid = taker < 22u && taker / 11u == owner &&
      ((const uint8_t *)match)[0x1708u + taker];
  if (local_taker < 22u && local_taker / 11u == mini_setpiece_u32(match, 0x1518u) &&
      ((const uint8_t *)match)[0x1708u + local_taker] &&
      (mini_setpiece_u32(match, 0x1514u) != 3u || !current_valid))
    taker = local_taker;
  const void *ai = mini_setpiece_team_ai(registry, side);
  const float *field = mini_setpiece_pointer(registry, 0x4a10u);
  MiniSoccerVector *world = (MiniSoccerVector *)((uint8_t *)formation + 0x3ba4u + kind * 0x84u);
  MiniSoccerVector local[11];
  memcpy(local, world, sizeof(local));
  /* The running AdjustGoalkick/Cornerkick callbacks are in attack-local
   * space. This later boundary is WORLD space: native AdjustBasePositionInplay
   * has already multiplied X/Z by direction before storing +0x3ba4. Convert
   * only the destinations our policy changed, never the keeper/taker/reserves. */
  const int changed = mini_setpiece_targets(match, ai, formation, field, side, taker, local) ||
      mini_setpiece_goalkick_targets(match, ai, field, side, taker, local);
  if (changed) {
    const float direction = (float)((const int8_t *)ai)[0x254u];
    for (unsigned order = 0; order < 11u; ++order) {
      const unsigned player = side * 11u + order;
      if (!((const uint8_t *)match)[0x1708u + player] ||
          mini_setpiece_u32(ai, 0x4c00u + order * 4u) == 0u ||
          (owner == side && player == taker)) continue;
      world[order] = (MiniSoccerVector){local[order].x * direction,
          local[order].y, local[order].z * direction};
    }
  }
}

static int mini_setpiece_guard(so_module *module, uintptr_t offset,
                                 uint32_t size, uint32_t expected) {
  if (offset > module->load_size || size > module->load_size - offset) return 0;
  const uint8_t *bytes = (const uint8_t *)module->load_base + offset;
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 16777619u;
  return hash == expected;
}
static void mini_soccer_setpieces_install(so_module *module) {
  mini_soccer_set_capability(MINI_SOCCER_CAP_SETPIECES, 0);
  if (!module || !module->load_base || !module->load_virtbase) return;
  static const struct { const char *symbol; uint32_t size, hash; } functions[] = {
    {"_ZN5match2ai4Team29SetOffencePlayerNumCornerKickEv", 76u, 0x027e1b2au},
    {"_ZN5match2ai13TeamFormation16AdjustCornerkickERKNS0_17InputBasePositionERNS_8registry13FormationInfoEPN4math7Vector3E", 5656u, 0x19b9aeacu},
    {"_ZN5match2ai13TeamFormation21AdjustSetPlayPositionENS_8registry13FormationInfo8DataKindEPKN8constant12BasePositionE", 740u, 0xa900aa78u},
    {"_ZN5match8registry14GlobalRegistry19GetInstanceForRetryEv", 16u, 0xe64bd888u},
    {"_ZNK5match8registry14GlobalRegistry13GetTeamAIInfoE8HomeAway", 36u, 0x29ba246cu},
    {"_ZN5match2ai13TeamFormation18UpdateBasePositionEPKN8constant12BasePositionEbbRKNS_8registry10TeamAIInfoE", 1640u, 0x3a27d427u},
    {"_ZN5match2ai13TeamFormation13AdjustSetplayERKNS0_17InputBasePositionERNS_8registry13FormationInfoEPN4math7Vector3EPNS8_10GameRandomE", 19244u, 0x544cd94au},
    {"_ZN5match2ai13TeamFormation14AdjustGoalkickERKNS0_17InputBasePositionERNS_8registry13FormationInfoEPN4math7Vector3E", 732u, 0xfcf662f5u},
    {"_ZN5match2ai13GetRestartPosENS_11RestartKindEPKNS_8registry9FieldInfoERKN4math7Vector3E8PlayerNo", 500u, 0xd52319e0u},
    {"_ZN5match2ai13GetRestartPosENS_11RestartKindEPKNS_8registry9FieldInfoENS_10MatchPhaseE8HomeAway", 160u, 0x6e74a975u},
    {"_ZN5match2ai5Judge17SetOutOfPlayTransE8HomeAwayNS_11RestartKindENS_15OutOfPlayReasonEPKN4math7Vector3E8FoulKind8PlayerNoSA_", 960u, 0xc1fc2417u},
    {"_ZN5match8registry14JudgeOutOfPlay15SetRestartPointERKN4math7Vector3E", 56u, 0xa423e2f7u},
    {"_ZN5match2ai13TeamFormation24AdjustBasePositionInplayENS_8registry13FormationInfo8DataKindEPKN8constant12BasePositionEbb", 16120u, 0x8e8d7093u}
  };
  uintptr_t entries[sizeof(functions) / sizeof(functions[0])];
  const uintptr_t base = (uintptr_t)module->load_virtbase;
  for (unsigned i = 0; i < sizeof(functions) / sizeof(functions[0]); ++i) {
    entries[i] = so_try_find_addr_rx(module, functions[i].symbol);
    if (!entries[i] || entries[i] < base ||
        !mini_setpiece_guard(module, entries[i] - base, functions[i].size, functions[i].hash))
      goto unavailable;
  }
  if (!mini_setpiece_guard(module, 0x389d5e0u, 16u, 0xf4cb3a53u) ||
      !mini_setpiece_guard(module, 0x38f78d0u, 16u, 0xa1865d73u) ||
      !mini_setpiece_guard(module, 0x388f650u, 16u, 0xd550ca74u) ||
      !mini_setpiece_guard(module, 0x384fcc0u, 16u, 0xef4236f7u) ||
      !mini_setpiece_guard(module, 0x3852200u, 16u, 0x84ca54a5u)) goto unavailable;
  mini_setpiece_corner_original = (void *)entries[1];
  mini_setpiece_adjust_original = (void *)entries[2];
  mini_setpiece_registry = (void *)entries[3];
  mini_setpiece_team_ai = (void *)entries[4];
  mini_setpiece_goalkick_original = (void *)entries[7];
  mini_setpiece_restart_original = (void *)entries[8];
  mini_setpiece_restart_phase_original = (void *)entries[9];
  hook_arm64((uintptr_t)module->load_base + entries[0] - base,
      (uintptr_t)mini_setpiece_offence_count);
  /* Patch only the PLT entries. The wrappers call the untouched native bodies. */
  hook_arm64((uintptr_t)module->load_base + 0x389d5e0u, (uintptr_t)mini_setpiece_corner);
  hook_arm64((uintptr_t)module->load_base + 0x38f78d0u, (uintptr_t)mini_setpiece_adjust);
  hook_arm64((uintptr_t)module->load_base + 0x388f650u, (uintptr_t)mini_setpiece_goalkick);
  hook_arm64((uintptr_t)module->load_base + 0x384fcc0u, (uintptr_t)mini_setpiece_restart);
  hook_arm64((uintptr_t)module->load_base + 0x3852200u, (uintptr_t)mini_setpiece_restart_phase);
  mini_soccer_set_capability(MINI_SOCCER_CAP_SETPIECES, 1);
  scene_runtime_note("mini soccer restarts", "Forward goal-kick ball with full native run-up installed");
  return;
unavailable:
  scene_runtime_note("mini soccer restarts", "Native restart ABI unavailable; experiment disabled");
}
