/* Isolated bench experiment. It uses an existing HOME reserve, owns no
 * career save, and admits only the audited Mobile match ABI. */
typedef enum { STORY_LAB_OFF, STORY_LAB_BENCH, STORY_LAB_PLAYER, STORY_LAB_OUT } StoryLabPhase;

static uint32_t story_lab_phase;
static uint32_t story_lab_member = 255u, story_lab_entry;
static uint32_t story_lab_last_requested = UINT32_MAX, story_lab_result_logged;
static uint32_t story_lab_camera_dirty;
static void *story_lab_cursor_info;
static uint32_t story_lab_cursor_slot = 24u;
static uint32_t story_lab_cursor_pad;
static uint8_t story_lab_cursor_cpu;
static uint32_t story_lab_stats[MINI_STORY_ACTION_COUNT];
static void (*story_lab_member_exec_original)(void *, void *, const void *);
static uint32_t (*story_lab_minute)(const void *);
static uint32_t (*story_lab_order_member)(const void *, uint32_t);
static uint32_t (*story_lab_can_change)(const void *, uint32_t, uint32_t, const void *);
static uint32_t (*story_lab_is_reserved)(const void *);
static uint32_t (*story_lab_add_reserve)(void *, uint32_t, uint32_t, uint32_t);
static const void *(*story_lab_player_info)(const void *, uint32_t);
static uint32_t (*story_lab_energy)(const void *);

static StoryLabPhase mini_story_lab_phase(void) {
  return __atomic_load_n(&story_lab_phase, __ATOMIC_ACQUIRE);
}

static int mini_story_lab_active(void) { return mini_story_lab_phase() != STORY_LAB_OFF; }

static void mini_story_lab_cursor_ready(void *info) {
  const StoryLabPhase phase = mini_story_lab_phase();
  if (!info) return;
  if (phase == STORY_LAB_OFF) {
    if (info == story_lab_cursor_info && story_lab_cursor_slot < 24u) {
      uint8_t *cursor = (uint8_t *)info + story_lab_cursor_slot * 0xa0u;
      if (cursor[0] == 0u && cursor[0x0du] == 1u &&
          mini_footballer_read(cursor, 0x10u) == UINT32_MAX) {
        cursor[0x0du] = story_lab_cursor_cpu;
        mini_footballer_write(cursor, 0x10u, story_lab_cursor_pad);
      }
    }
    story_lab_cursor_info = NULL;
    story_lab_cursor_slot = 24u;
    return;
  }
  if (info != story_lab_cursor_info || story_lab_cursor_slot >= 24u) {
    story_lab_cursor_info = info;
    story_lab_cursor_slot = mini_footballer_home_slot(info);
    if (story_lab_cursor_slot >= 24u) return;
    const uint8_t *cursor = (uint8_t *)info + story_lab_cursor_slot * 0xa0u;
    story_lab_cursor_pad = mini_footballer_read(cursor, 0x10u);
    story_lab_cursor_cpu = cursor[0x0du];
  }
  uint8_t *cursor = (uint8_t *)info + story_lab_cursor_slot * 0xa0u;
  if (cursor[0] != 0u || cursor[6]) {
    story_lab_cursor_slot = 24u;
    return;
  }
  if (phase == STORY_LAB_PLAYER) {
    cursor[0x0du] = story_lab_cursor_cpu;
    mini_footballer_write(cursor, 0x10u, story_lab_cursor_pad);
  } else {
    cursor[0x0du] = 1u;
    mini_footballer_write(cursor, 0x10u, UINT32_MAX);
    mini_footballer_store_player(cursor, 255u);
  }
}

static void mini_story_lab_begin(void) {
  story_lab_cursor_info = NULL;
  story_lab_cursor_slot = 24u;
  story_lab_member = 255u;
  story_lab_entry = story_lab_result_logged = 0u;
  story_lab_last_requested = UINT32_MAX;
  memset(story_lab_stats, 0, sizeof(story_lab_stats));
  __atomic_store_n(&story_lab_camera_dirty, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&story_lab_phase, STORY_LAB_BENCH, __ATOMIC_RELEASE);
}

static void mini_story_lab_end(void) {
  __atomic_store_n(&story_lab_phase, STORY_LAB_OFF, __ATOMIC_RELEASE);
  __atomic_store_n(&story_lab_camera_dirty, 0u, __ATOMIC_RELEASE);
}

/* This consumer is the native write-side team AI update. The existing native
 * MemberChange controller still applies the accepted request at a stoppage. */
static void mini_story_lab_member_exec(void *change, void *team, const void *registry) {
  story_lab_member_exec_original(change, team, registry);
  const StoryLabPhase phase = mini_story_lab_phase();
  if (phase == STORY_LAB_OFF || !change || !team || !registry ||
      mini_footballer_read(change, 8u) != 0u || !mini_soccer_native_teams[0].ready ||
      mini_soccer_players_setup_failed()) return;
  const void *global = mini_soccer_native_registry();
  const uint8_t *match = global ? mini_footballer_pointer(global, 0x4f0u) : NULL;
  void *cursor = global ? mini_footballer_pointer(global, 0x310u) : NULL;
  const void *orders = global ? mini_footballer_get_orders(global, 0u) : NULL;
  if (!match || !cursor || !orders) return;
  mini_story_lab_cursor_ready(cursor);
  if (story_lab_cursor_slot >= 24u) return;
  const uint32_t minute = story_lab_minute(registry);
  if (minute > 120u) return;
  const uint32_t member = __atomic_load_n(&story_lab_member, __ATOMIC_ACQUIRE);
  const uint32_t actor = member < 40u ? mini_footballer_get_player(orders, member) : 255u;
  const int on_field = actor < 11u && (mini_soccer_native_teams[0].admitted & (1u << actor)) &&
      match[0x1708u + actor];
  if (phase == STORY_LAB_BENCH && on_field) {
    if (!mini_soccer_footballer_begin(minute)) return;
    mini_footballer_member = member;
    mini_footballer_actor = actor;
    mini_footballer_waiting_plan = 0u;
    __atomic_store_n(&story_lab_entry, minute, __ATOMIC_RELEASE);
    __atomic_store_n(&story_lab_phase, STORY_LAB_PLAYER, __ATOMIC_RELEASE);
    mini_story_lab_cursor_ready(cursor);
    mini_soccer_footballer_cursor_info_ready(cursor);
    __atomic_store_n(&story_lab_camera_dirty, 1u, __ATOMIC_RELEASE);
    char message[96];
    snprintf(message, sizeof(message), "entry confirmed minute=%u member=%u actor=%u", minute, member, actor);
    scene_runtime_note("mini story lab", message);
    return;
  }
  const int open_play = mini_footballer_read(match, 0x116cu) == 1u;
  if (phase == STORY_LAB_PLAYER && !on_field && open_play) {
    mini_soccer_footballer_end();
    __atomic_store_n(&story_lab_phase, STORY_LAB_OUT, __ATOMIC_RELEASE);
    mini_story_lab_cursor_ready(cursor);
    __atomic_store_n(&story_lab_camera_dirty, 1u, __ATOMIC_RELEASE);
    scene_runtime_note("mini story lab", "player no longer in lineup; returned to COM");
    return;
  }
  if (phase != STORY_LAB_BENCH || !open_play || minute < 65u ||
      story_lab_last_requested == minute || !((const uint8_t *)team)[0x8du]) return;
  uint8_t *reservations = (uint8_t *)team + 0x90u;
  if (story_lab_is_reserved(reservations)) return;
  uint32_t incoming = member;
  for (unsigned order = 11u; incoming >= 40u && order < 18u; ++order) {
    const uint32_t reserve = story_lab_order_member(orders, order);
    if (reserve < 40u && story_lab_can_change(orders, order, reserve, cursor))
      incoming = reserve;
  }
  if (incoming >= 40u) return;
  uint32_t outgoing = 255u;
  unsigned lowest_energy = 101u;
  for (unsigned order = 0u; order < 11u; ++order) {
    const MiniSoccerNativeTeam *mapping = &mini_soccer_native_teams[0];
    if (!(mapping->admitted & (1u << order)) || !mapping->plan_slot[order] ||
        !match[0x1708u + order]) continue;
    const uint32_t current = story_lab_order_member(orders, order);
    if (current >= 40u || current == incoming || !story_lab_can_change(orders, order, current, cursor))
      continue;
    const void *player = story_lab_player_info(global, order);
    const unsigned energy = player ? story_lab_energy(player) : 100u;
    if (energy < lowest_energy) {
      outgoing = current;
      lowest_energy = energy;
    }
  }
  const MiniStoryFixture debut = {.kind = MINI_STORY_LEAGUE, .earliest = 65u, .deadline = 75u};
  const uint32_t home = __atomic_load_n(&pause_scores[0], __ATOMIC_RELAXED);
  const uint32_t away = __atomic_load_n(&pause_scores[1], __ATOMIC_RELAXED);
  if (outgoing >= 40u || !mini_story_should_request_entry(&debut, minute, home < away, lowest_energy))
    return;
  story_lab_last_requested = minute;
  /* Same incoming/outgoing argument order as native Match Plan reservations. */
  if (story_lab_add_reserve(reservations, 1u, incoming, outgoing)) {
    __atomic_store_n(&story_lab_member, incoming, __ATOMIC_RELEASE);
    char message[112];
    snprintf(message, sizeof(message), "requested native substitution minute=%u in=%u out=%u", minute, incoming, outgoing);
    scene_runtime_note("mini story lab", message);
  }
}

static void mini_story_lab_stats_snapshot(const void *stats) {
  const uint32_t member = __atomic_load_n(&story_lab_member, __ATOMIC_ACQUIRE);
  if (!mini_story_lab_active() || !__atomic_load_n(&story_lab_entry, __ATOMIC_ACQUIRE) ||
      member >= 40u || !pause_stats_player || !pause_player_data) return;
  const void *player = pause_stats_player(stats, 0u, member);
  if (!player) return;
  static const unsigned kinds[] = {0x32u, 0x17u, 0x11u, 0u};
  for (unsigned i = 0u; i < MINI_STORY_ACTION_COUNT; ++i)
    __atomic_store_n(&story_lab_stats[i], pause_player_data(player, kinds[i], 5u), __ATOMIC_RELAXED);
}

static void mini_story_lab_log_result(void) {
  if (!mini_story_lab_active() ||
      __atomic_exchange_n(&story_lab_result_logged, 1u, __ATOMIC_ACQ_REL)) return;
  char message[144];
  snprintf(message, sizeof(message), "full time entry=%u tackles=%u passes=%u on_target=%u goals=%u",
      __atomic_load_n(&story_lab_entry, __ATOMIC_ACQUIRE),
      __atomic_load_n(&story_lab_stats[0], __ATOMIC_RELAXED),
      __atomic_load_n(&story_lab_stats[1], __ATOMIC_RELAXED),
      __atomic_load_n(&story_lab_stats[2], __ATOMIC_RELAXED),
      __atomic_load_n(&story_lab_stats[3], __ATOMIC_RELAXED));
  scene_runtime_note("mini story lab", message);
}

static void mini_story_lab_apply_camera(void) {
  if (!mini_story_lab_active() ||
      !__atomic_exchange_n(&story_lab_camera_dirty, 0u, __ATOMIC_ACQ_REL)) return;
  uint8_t *settings = pause_settings_tmpdb_camera(NULL);
  void *listener = match_listener_instance ? *match_listener_instance : NULL;
  if (!settings || !listener || !pause_match_listener_set_camera_from_tmpdb) {
    __atomic_store_n(&story_lab_camera_dirty, 1u, __ATOMIC_RELEASE);
    return;
  }
  const int fixed = mini_story_lab_phase() == STORY_LAB_PLAYER;
  settings[0] = fixed ? 10u : 5u;
  settings[1] = fixed ? 1u : 0u;
  pause_match_listener_set_camera_from_tmpdb(listener, 1u);
  __atomic_add_fetch(&pause_camera_revision, 1u, __ATOMIC_ACQ_REL);
  scene_runtime_note("mini story lab", fixed ? "PLAYER camera requested" : "Dynamic Wide camera requested");
}

static int mini_story_lab_guard(const so_module *module, uintptr_t address, size_t size, uint32_t expected) {
  if (!module || !module->load_base || !module->load_virtbase ||
      address >= module->load_size || size > module->load_size - address) return 0;
  const uint8_t *body = (const uint8_t *)module->load_base + address;
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < size; ++i) hash = (hash ^ body[i]) * 16777619u;
  return hash == expected;
}

static void mini_story_lab_install(so_module *module) {
  static const struct { uintptr_t address; size_t size; uint32_t hash; } pins[] = {
    {0x3891600u,16u,0x6df3416bu}, {0x62b787cu,1304u,0xe2cd1e7du},
    {0x68131b4u,308u,0x5da7dfd1u}, {0x6809000u,56u,0xd368fa6du},
    {0x6808f60u,16u,0x853c092du}, {0x683ac70u,56u,0x035f6fedu},
    {0x681d198u,36u,0x6e3964f4u}, {0x67e5930u,36u,0xa4b2b855u},
    {0x6812ba4u,28u,0x25849f62u}, {0x6800d94u,100u,0xca91edb3u},
    {0x6800b88u,156u,0xfd51ea3cu}, {0x66b4b78u,220u,0x2df9c03bu},
    {0x67d59ecu,236u,0x15a2e8bau}, {0x67d4a18u,2396u,0x41cbfaa3u},
    {0x67d40b4u,2404u,0xae7d7dcau}, {0x66b42b4u,48u,0xe76bdf17u},
  };
  if (!mini_soccer_footballer_available()) return;
  for (unsigned i = 0; i < sizeof(pins)/sizeof(pins[0]); ++i)
    if (!mini_story_lab_guard(module, pins[i].address, pins[i].size, pins[i].hash)) return;
  const uintptr_t rx = (uintptr_t)module->load_virtbase;
  story_lab_member_exec_original = (void *)(rx + 0x62b787cu);
  story_lab_can_change = (void *)(rx + 0x68131b4u);
  story_lab_add_reserve = (void *)(rx + 0x6809000u);
  story_lab_is_reserved = (void *)(rx + 0x6808f60u);
  story_lab_minute = (void *)(rx + 0x683ac70u);
  story_lab_energy = (void *)(rx + 0x681d198u);
  story_lab_player_info = (void *)(rx + 0x67e5930u);
  story_lab_order_member = (void *)(rx + 0x6812ba4u);
  hook_arm64((uintptr_t)module->load_base + 0x3891600u, (uintptr_t)mini_story_lab_member_exec);
  competition_frontend_story_set_bench_test(1);
  scene_runtime_note("mini story lab", "native fingerprints passed; opt-in bench test available");
}
