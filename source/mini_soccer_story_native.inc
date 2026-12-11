/* Story and the bench test share the native member-change and camera lifecycle. */
typedef enum { STORY_LAB_OFF, STORY_LAB_BENCH, STORY_LAB_PLAYER, STORY_LAB_OUT } StoryLabPhase;
_Static_assert(STORY_LAB_PLAYER == 2 && STORY_LAB_OUT == 3,
               "Story camera hook checks phase bit 1");

uint32_t story_lab_phase;
static uint32_t story_lab_member = 255u, story_lab_entry;
static uint32_t story_lab_last_requested, story_lab_result_logged;
static uint32_t story_lab_entry_notes;
static uint32_t story_lab_played, story_lab_career;
static uint32_t story_lab_previous_difficulty;
static MiniStoryFixture story_lab_fixture;
static MiniStoryPlayer story_lab_profile;
uintptr_t story_lab_camera_env_resume, story_lab_camera_env_registered;
extern void pes_story_camera_env_hook(void);
static uint32_t (*story_lab_camera_plugin_id)(void *);
static uint32_t story_lab_clock_verified;
static uint32_t story_lab_clock_pending;
static uint32_t story_lab_entering;
static void *story_lab_cursor_info;
static uint32_t story_lab_cursor_slot = 24u;
static uint32_t story_lab_cursor_personal;
static uint8_t story_lab_cursor_flags[3];
static uint32_t story_lab_stats[MINI_STORY_ACTION_COUNT];
static void (*story_lab_team_update_original)(void *, const void *, void *);
static void (*story_lab_flow_timer_original)(void *);
static void (*story_lab_cursor_update_original)(void *, const void *, void *, void *);
static uint32_t (*story_lab_minute)(const void *);
static uint32_t (*story_lab_order_member)(const void *, uint32_t);
static uint32_t (*story_lab_can_change)(const void *, uint32_t, uint32_t, const void *);
static uint32_t (*story_lab_is_selected)(const void *, uint32_t);
static uint32_t (*story_lab_add_reserve)(void *, uint32_t, uint32_t, uint32_t);
static const void *(*story_lab_player_info)(const void *, uint32_t);
static uint32_t (*story_lab_energy)(const void *);
static void (*story_lab_member_change_original)(void *, void *const *, const void *);
static void mini_story_lab_update_lineup(void *cursor);

static StoryLabPhase mini_story_lab_phase(void) {
  return __atomic_load_n(&story_lab_phase, __ATOMIC_ACQUIRE);
}

static int mini_story_lab_active(void) { return mini_story_lab_phase() != STORY_LAB_OFF; }

static uint32_t mini_story_locked_difficulty(void) {
  return mini_story_lab_active() ? story_lab_fixture.locked_difficulty : 0u;
}

static int mini_story_knockout_active(void) {
  return mini_story_lab_active() && story_lab_fixture.week &&
      story_lab_fixture.kind == MINI_STORY_LEAGUE;
}

static uint32_t mini_story_match_length(void) {
  if (story_lab_clock_verified && story_lab_career &&
      story_lab_fixture.kind == MINI_STORY_LEAGUE &&
      !story_lab_fixture.starter && mini_story_lab_phase() == STORY_LAB_BENCH)
    return 3u;
  return story_lab_fixture.length;
}

static void mini_story_finish_spectator_clock(const void *registry) {
  if (!story_lab_clock_verified || !story_lab_career ||
      story_lab_fixture.kind != MINI_STORY_LEAGUE || story_lab_fixture.starter)
    return;
  // Flow::ExecTimer reads GameRegistry->MatchEnv for each new tick. The
  // tmpdb conversion writes minutes at +0x58. Change only that coefficient
  // so the accumulated match clock, stoppage time and period remain intact.
  uint8_t *env = mini_footballer_pointer(registry, 0x590u);
  if (!env) return;
  float minutes;
  memcpy(&minutes, env + 0x58u, sizeof(minutes));
  if (minutes != 3.f && minutes != (float)story_lab_fixture.length) return;
  void *match = exhibition_get_tmpdb_match();
  if (match && exhibition_match_set_match_time)
    exhibition_match_set_match_time(match, story_lab_fixture.length);
  if (minutes != 3.f) return;
  minutes = (float)story_lab_fixture.length;
  memcpy(env + 0x58u, &minutes, sizeof(minutes));
  scene_runtime_note("mini story", "match clock switched from 3-minute to 5-minute pace");
}

static uint32_t mini_story_match_order(void) {
  static const uint8_t starter_orders[] = {2u, 7u, 10u};
  return story_lab_fixture.starter ? starter_orders[story_lab_profile.role] : 11u;
}

static int mini_story_match_card(uint32_t side, uint32_t order, uint32_t member, MiniStoryPlayer *player) {
  if (side || !story_lab_career || !mini_story_lab_active()) return 0;
  if (live_gameplan_window || live_gameplan_open_requested) {
    const uint32_t created = __atomic_load_n(&story_lab_member, __ATOMIC_ACQUIRE);
    if (created >= 40u || member != created) return 0;
  } else if (order != mini_story_match_order()) return 0;
  *player = story_lab_profile;
  return 1;
}

int pes_controller_story_gameplan_profile(MiniStoryPlayer *player) {
  if (!mini_story_lab_active() || !story_lab_career) return 0;
  *player = story_lab_profile;
  return 1;
}

int pes_controller_story_spectating(void) {
  const StoryLabPhase phase = mini_story_lab_phase();
  return story_lab_career && (phase == STORY_LAB_OUT ||
      (phase == STORY_LAB_BENCH && !story_lab_fixture.starter));
}

static int mini_story_match_bind(void *match) {
  if (!story_lab_career || !mini_story_lab_active()) return 1;
  void *common = exhibition_matchplan_common_side(0u);
  const uint32_t side = 0u;
  unsigned char *team = match && exhibition_tmpdb_match_get_team
      ? exhibition_tmpdb_match_get_team(match, &side) : NULL;
  if (!common || !team || !matchplan_common_get_member_id || !matchplan_common_get_player_num ||
      !match_tmpdb_match_get_player) return 0;
  const uint32_t count = matchplan_common_get_player_num(common);
  const uint32_t order = mini_story_match_order();
  if (count <= order || count > 40u) return 0;
  const uint32_t member = matchplan_common_get_member_id(common, order);
  if (member >= count) return 0;
  unsigned char *record = (unsigned char *)match_tmpdb_match_get_player(match, &side, &member);
  if (!record || record != (unsigned char *)match + 0x1248u + member * 0x380u) return 0;
  const uint32_t id = mini_footballer_read(record, 0x30u);
  if (!id || id != mini_footballer_read(team, 0x114u + member * 8u)) return 0;

  uint8_t used_shirts[100] = {0};
  for (uint32_t other = 0u; other < count; ++other) {
    uint16_t used;
    memcpy(&used, team + 0x25cu + other * 2u, sizeof(used));
    if (other != member && used < sizeof(used_shirts)) used_shirts[used] = 1u;
  }
  uint16_t shirt = story_lab_profile.shirt;
  while (used_shirts[shirt]) shirt = shirt == 99u ? 1u : shirt + 1u;
  if (shirt != story_lab_profile.shirt &&
      __atomic_load_n(&story_lab_member, __ATOMIC_ACQUIRE) >= count) {
    char note[96];
    snprintf(note, sizeof(note), "preferred shirt used by updated squad; selected %u for this fixture", shirt);
    scene_runtime_note("mini story", note);
  }
  mini_story_profile_apply(record, &story_lab_profile, story_lab_fixture.ratings);
  memcpy(team + 0x25cu + member * 2u, &shirt, sizeof(shirt));
  mini_story_profile_bind_match(id, &story_lab_profile);
  if (__atomic_exchange_n(&story_lab_member, member, __ATOMIC_ACQ_REL) != member) {
    char note[96];
    snprintf(note, sizeof(note), "match profile bound member=%u order=%u starter=%u",
        member, order, story_lab_fixture.starter);
    scene_runtime_note("mini story", note);
  }
  return 1;
}

static int mini_story_lab_parked_cursor(const uint8_t *cursor) {
  const uint32_t personal = mini_footballer_read(cursor, 0x18u);
  const uint32_t pad = mini_footballer_read(cursor, 0x10u);
  return cursor[0] == 0u && !cursor[6] && cursor[0x0du] == 1u &&
      (pad == UINT32_MAX || pad == 0u) &&
      (personal == story_lab_cursor_personal || personal == 32u);
}

static void mini_story_lab_restore_home_cursor(uint8_t *cursor) {
  memcpy(cursor + 3u, story_lab_cursor_flags, sizeof(story_lab_cursor_flags));
  cursor[0x0du] = 0u;
  mini_footballer_write(cursor, 0x10u, 0u);
  mini_footballer_write(cursor, 0x18u, story_lab_cursor_personal);
}

static void mini_story_lab_cursor_ready(void *info) {
  if (!info) return;
  const StoryLabPhase phase = mini_story_lab_phase();
  if (phase == STORY_LAB_OFF) {
    if (info == story_lab_cursor_info && story_lab_cursor_slot < 24u) {
      uint8_t *cursor = (uint8_t *)info + story_lab_cursor_slot * 0xa0u;
      if (mini_story_lab_parked_cursor(cursor)) mini_story_lab_restore_home_cursor(cursor);
      story_lab_cursor_info = NULL;
      story_lab_cursor_slot = 24u;
    }
    return;
  }
  const uint32_t fresh = mini_footballer_home_slot(info);
  if (fresh > 24u) return; // Ambiguous native HOME ownership.
  if (fresh < 24u) {
    const uint8_t *cursor = (uint8_t *)info + fresh * 0xa0u;
    const uint32_t personal = mini_footballer_read(cursor, 0x18u);
    if (personal < 32u) {
      if (story_lab_cursor_slot >= 24u)
        scene_runtime_note("mini story lab", "captured the native HOME P1 seat");
      if (story_lab_cursor_slot != fresh || story_lab_cursor_personal != personal) {
        story_lab_cursor_slot = fresh;
        story_lab_cursor_personal = personal;
        memcpy(story_lab_cursor_flags, cursor + 3u, sizeof(story_lab_cursor_flags));
      }
    } else if (story_lab_cursor_slot != fresh) return;
  } else if (story_lab_cursor_slot >= 24u ||
      !mini_story_lab_parked_cursor((uint8_t *)info + story_lab_cursor_slot * 0xa0u)) {
    return;
  }
  // CursorInfo is copied by the registry. The saved HOME seat belongs to this
  // fixture and survives a different snapshot address after a substitution.
  story_lab_cursor_info = info;
  uint8_t *cursor = (uint8_t *)info + story_lab_cursor_slot * 0xa0u;
  if (phase == STORY_LAB_PLAYER ||
      (phase == STORY_LAB_BENCH && (story_lab_fixture.starter ||
          __atomic_load_n(&story_lab_entering, __ATOMIC_ACQUIRE)))) {
    mini_story_lab_restore_home_cursor(cursor);
  } else {
    cursor[0x0du] = 1u;
    mini_footballer_write(cursor, 0x10u, UINT32_MAX);
    mini_footballer_store_player(cursor, 255u);
  }
}

static int mini_story_lab_owns_cursor(const uint8_t *cursor, uint32_t actor) {
  return cursor && actor < 11u && cursor[0] == 0u && !cursor[6] && !cursor[0x0du] &&
      mini_footballer_read(cursor, 0x10u) == 0u &&
      mini_footballer_read(cursor, 0x18u) == story_lab_cursor_personal &&
      cursor[0x6cu] == 3u &&
      mini_footballer_read(cursor, 0x20u) == actor &&
      mini_footballer_read(cursor, 0x24u) == actor;
}

static int mini_story_lab_cursor_has_player(const void *info, uint32_t actor) {
  const uint32_t slot = story_lab_cursor_slot;
  return info && slot < 24u &&
      mini_footballer_read(info, 0x1508u + slot * 4u) == 3u &&
      mini_story_lab_owns_cursor((const uint8_t *)info + slot * 0xa0u, actor);
}

/* Sub::Exec publishes this CursorInfo at WriteUnlock. Rebind on the writer
 * so the next native snapshot carries the HOME pad and its fixed player. */
static void mini_story_lab_cursor_update(void *self, const void *registry,
                                         void *teams, void *info) {
  if (mini_story_lab_phase() == STORY_LAB_BENCH) mini_story_lab_update_lineup(NULL);
  if (mini_story_lab_active() && mini_soccer_footballer_active()) {
    mini_story_lab_cursor_ready(info);
    mini_soccer_footballer_cursor_info_ready(info);
  }
  story_lab_cursor_update_original(self, registry, teams, info);
  if (!mini_story_lab_active()) return;
  mini_story_lab_cursor_ready(info);
  if (mini_soccer_footballer_active())
    mini_soccer_footballer_cursor_info_ready(info);
  mini_story_lab_update_lineup(info);
}

static void mini_story_lab_begin(const MiniStoryFixture *fixture, const MiniStoryPlayer *player) {
  story_lab_fixture = fixture ? *fixture : (MiniStoryFixture){
      .kind = MINI_STORY_LEAGUE, .length = 7u, .earliest = 65u, .deadline = 75u};
  if (player) story_lab_profile = *player;
  story_lab_career = player != NULL;
  story_lab_cursor_info = NULL;
  story_lab_cursor_slot = 24u;
  story_lab_entering = 0u;
  story_lab_member = 255u;
  story_lab_entry = story_lab_result_logged = story_lab_played = 0u;
  story_lab_last_requested = UINT32_MAX;
  story_lab_entry_notes = 0u;
  __atomic_store_n(&story_lab_clock_pending, 0u, __ATOMIC_RELEASE);
  memset(story_lab_stats, 0, sizeof(story_lab_stats));
  story_lab_previous_difficulty = __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE);
  __atomic_store_n(&story_lab_phase, STORY_LAB_BENCH, __ATOMIC_RELEASE);
  if (story_lab_fixture.locked_difficulty)
    exhibition_apply_cpu_level(story_lab_fixture.locked_difficulty, NULL);
}

static void mini_story_lab_end(void) {
  const uint32_t locked = mini_story_locked_difficulty();
  __atomic_store_n(&story_lab_phase, STORY_LAB_OFF, __ATOMIC_RELEASE);
  __atomic_store_n(&story_lab_entering, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&story_lab_clock_pending, 0u, __ATOMIC_RELEASE);
  if (locked) exhibition_apply_cpu_level(story_lab_previous_difficulty, NULL);
  mini_story_profile_bind_match(0u, NULL);
}

enum {
  STORY_ENTRY_WRITER = 1u << 0,
  STORY_ENTRY_WRITER_MISMATCH = 1u << 1,
  STORY_ENTRY_NO_MEMBER = 1u << 2,
  STORY_ENTRY_NO_OUTGOING = 1u << 3,
  STORY_ENTRY_QUEUED = 1u << 4,
  STORY_ENTRY_PUBLISHED = 1u << 5,
  STORY_ENTRY_NO_CURSOR = 1u << 6,
  STORY_ENTRY_P1_INPUT = 1u << 7,
  STORY_ENTRY_CAMERA_REQUESTED = 1u << 8,
  STORY_ENTRY_CAMERA_ACTIVE = 1u << 9,
  STORY_ENTRY_NATIVE_SWAP = 1u << 10
};

static int mini_story_lab_first_entry_note(uint32_t note) {
  return !(__atomic_fetch_or(&story_lab_entry_notes, note, __ATOMIC_RELAXED) & note);
}

static int mini_story_lab_accepts_pad(const void *cursor, uint32_t player) {
  if (!mini_soccer_footballer_active() ||
      !__atomic_load_n(&story_lab_entering, __ATOMIC_ACQUIRE) ||
      !mini_story_lab_owns_cursor(cursor, player)) return 0;
  if (mini_story_lab_first_entry_note(STORY_ENTRY_P1_INPUT))
    scene_runtime_note("mini story lab", "fixed character reached native P1 input");
  return 1;
}

/* The cursor writer can take ownership during a restart as soon as the live
 * match publishes the incoming member. It runs across the halftime/restart
 * periods when the main Flow timer may be suspended. */
static void mini_story_lab_update_lineup(void *cursor) {
  const StoryLabPhase phase = mini_story_lab_phase();
  if (phase == STORY_LAB_OFF || phase == STORY_LAB_OUT || !mini_soccer_native_teams[0].ready ||
      mini_soccer_players_setup_failed()) return;
  const void *global = mini_soccer_native_registry();
  const uint8_t *match = global ? mini_footballer_pointer(global, 0x4f0u) : NULL;
  if (!match) return;
  const uint32_t status = mini_footballer_read(match, 0x116cu);
  if (status != 1u && status != 3u) return;
  const void *orders = mini_footballer_get_orders(global, 0u);
  if (!orders) return;
  const uint32_t minute = story_lab_minute(global);
  if (minute > 120u) return;
  const uint32_t member = __atomic_load_n(&story_lab_member, __ATOMIC_ACQUIRE);
  const uint32_t actor = member < 40u ? mini_footballer_get_player(orders, member) : 255u;
  const int on_field = actor < 11u && match[0x1708u + actor];
  if (phase == STORY_LAB_BENCH && !story_lab_fixture.starter && member < 40u &&
      match_global_registry_get_team_ai_info) {
    const uint8_t *team = match_global_registry_get_team_ai_info(global, 0u);
    if (team && story_lab_is_selected(team + 0x90u, member) &&
        mini_story_lab_first_entry_note(STORY_ENTRY_PUBLISHED))
      scene_runtime_note("mini story lab", "substitution published to the native match flow");
  }
  if (phase == STORY_LAB_BENCH && on_field) {
    if (!__atomic_load_n(&story_lab_entering, __ATOMIC_ACQUIRE)) {
      if (!mini_soccer_footballer_begin(minute)) return;
      mini_footballer_member = member;
      mini_footballer_actor = actor;
      mini_footballer_waiting_plan = 0u;
      mini_footballer_use_live_entry = 1u;
      __atomic_store_n(&story_lab_entry, story_lab_fixture.starter ? 0u : minute, __ATOMIC_RELEASE);
      __atomic_store_n(&story_lab_entering, 1u, __ATOMIC_RELEASE);
    }
    if (!cursor) return;
    if (!mini_story_lab_cursor_has_player(cursor, actor)) {
      if (mini_story_lab_first_entry_note(STORY_ENTRY_NO_CURSOR))
        scene_runtime_note("mini story lab", "player on field; waiting for the native P1 binding");
      return;
    }
    __atomic_store_n(&story_lab_played, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&story_lab_phase, STORY_LAB_PLAYER, __ATOMIC_RELEASE);
    __atomic_store_n(&story_lab_clock_pending, 1u, __ATOMIC_RELEASE);
    char message[96];
    snprintf(message, sizeof(message), "entry confirmed minute=%u member=%u actor=%u P1=%u",
        __atomic_load_n(&story_lab_entry, __ATOMIC_ACQUIRE), member, actor, story_lab_cursor_slot);
    scene_runtime_note("mini story lab", message);
    return;
  }
  if (phase == STORY_LAB_PLAYER && !on_field && status == 1u) {
    mini_soccer_footballer_end();
    __atomic_store_n(&story_lab_phase, STORY_LAB_OUT, __ATOMIC_RELEASE);
    scene_runtime_note("mini story lab", "player no longer in lineup; returned to COM");
  }
}

static void mini_story_lab_flow_timer(void *flow) {
  story_lab_flow_timer_original(flow);
  if (!mini_story_lab_active()) return;
  const void *global = mini_soccer_native_registry();
  const void *match = global ? mini_footballer_pointer(global, 0x4f0u) : NULL;
  if (!match || mini_footballer_read(match, 0x116cu) != 1u) return;
  pause_resume_reveal();
  if (__atomic_exchange_n(&story_lab_clock_pending, 0u, __ATOMIC_ACQ_REL))
    mini_story_finish_spectator_clock(global);
}

static void mini_story_lab_member_change(void *self, void *const *orders, const void *changes) {
  story_lab_member_change_original(self, orders, changes);
  if (mini_story_lab_phase() != STORY_LAB_BENCH || !orders || !orders[0]) return;
  const uint32_t member = __atomic_load_n(&story_lab_member, __ATOMIC_ACQUIRE);
  const uint32_t actor = member < 40u ? mini_footballer_get_player(orders[0], member) : 255u;
  if (actor >= 11u || !mini_story_lab_first_entry_note(STORY_ENTRY_NATIVE_SWAP)) return;
  char message[96];
  snprintf(message, sizeof(message), "native lineup swapped member=%u into HOME actor=%u", member, actor);
  scene_runtime_note("mini story lab", message);
}

/* Sub::Exec calls Team::Update with its WriteLock payload and publishes
 * that copy at WriteUnlock. Queue after the stock AI has built its data.
 * A write to GlobalRegistry::GetTeamAIInfo edits the read copy and can
 * disappear at the next commit before Flow checks the substitution. */
static void mini_story_lab_team_update(void *self, const void *registry, void *team) {
  story_lab_team_update_original(self, registry, team);
  if (mini_story_lab_phase() != STORY_LAB_BENCH || story_lab_fixture.starter ||
      !self || !team || mini_footballer_read(self, 8u) != 0u ||
      !mini_soccer_native_teams[0].ready || mini_soccer_players_setup_failed()) return;
  const void *global = mini_soccer_native_registry();
  const uint8_t *match = global ? mini_footballer_pointer(global, 0x4f0u) : NULL;
  if (!match) return;
  const uint32_t status = mini_footballer_read(match, 0x116cu);
  if (status != 1u && status != 3u) return;
  const uint32_t minute = story_lab_minute(global);
  if (minute > 120u || minute < story_lab_fixture.earliest ||
      story_lab_last_requested == minute) return;
  const void *owner = mini_footballer_pointer(global, 0x2a70u);
  if (!owner || mini_footballer_read(owner, 0u) != 1u ||
      mini_footballer_pointer(owner, 0x18u) != team ||
      mini_footballer_pointer(owner, 8u) == team) {
    if (mini_story_lab_first_entry_note(STORY_ENTRY_WRITER_MISMATCH))
      scene_runtime_note("mini story lab", "native HOME TeamAI write owner unavailable");
    return;
  }
  if (mini_story_lab_first_entry_note(STORY_ENTRY_WRITER))
    scene_runtime_note("mini story lab", "native HOME TeamAI writer reached");
  const void *orders = mini_footballer_get_orders(global, 0u);
  const void *cursor = mini_footballer_pointer(global, 0x310u);
  if (!orders || !cursor) return;
  uint8_t *reservations = team + 0x90u;
  uint32_t incoming = __atomic_load_n(&story_lab_member, __ATOMIC_ACQUIRE);
  if (!story_lab_career && incoming >= 40u) {
    for (unsigned order = 11u; incoming >= 40u && order < 18u; ++order) {
      const uint32_t reserve = story_lab_order_member(orders, order);
      if (reserve < 40u && story_lab_can_change(orders, order, reserve, cursor))
        incoming = reserve;
    }
  }
  if (incoming >= 40u) {
    if (mini_story_lab_first_entry_note(STORY_ENTRY_NO_MEMBER))
      scene_runtime_note("mini story lab", "created player has no bound native member");
    return;
  }
  const uint32_t bench_order = mini_soccer_native_order(orders, incoming);
  if (bench_order < 11u || bench_order >= 40u ||
      story_lab_is_selected(reservations, incoming)) return;
  uint32_t outgoing = 255u;
  unsigned lowest_energy = 101u;
  for (unsigned order = 0u; order < 11u; ++order) {
    const MiniSoccerNativeTeam *mapping = &mini_soccer_native_teams[0];
    if (!(mapping->admitted & (1u << order)) || !mapping->plan_slot[order] ||
        !match[0x1708u + order]) continue;
    const uint32_t current = story_lab_order_member(orders, order);
    if (current >= 40u || current == incoming || story_lab_is_selected(reservations, current) ||
        !story_lab_can_change(orders, order, current, cursor))
      continue;
    const void *player = story_lab_player_info(global, order);
    const unsigned energy = player ? story_lab_energy(player) : 100u;
    if (energy < lowest_energy) {
      outgoing = current;
      lowest_energy = energy;
    }
  }
  const uint32_t home = __atomic_load_n(&pause_scores[0], __ATOMIC_RELAXED);
  const uint32_t away = __atomic_load_n(&pause_scores[1], __ATOMIC_RELAXED);
  if (!mini_story_should_request_entry(&story_lab_fixture, minute, home < away, lowest_energy)) return;
  if (outgoing >= 40u) {
    if (mini_story_lab_first_entry_note(STORY_ENTRY_NO_OUTGOING))
      scene_runtime_note("mini story lab", "no eligible HOME outfield player to replace");
    return;
  }
  /* Same incoming/outgoing argument order as native Match Plan reservations. */
  if (story_lab_add_reserve(reservations, 1u, incoming, outgoing)) {
    story_lab_last_requested = minute;
    __atomic_store_n(&story_lab_member, incoming, __ATOMIC_RELEASE);
    if (mini_story_lab_first_entry_note(STORY_ENTRY_QUEUED)) {
      char message[112];
      snprintf(message, sizeof(message), "queued native substitution minute=%u in=%u out=%u", minute, incoming, outgoing);
      scene_runtime_note("mini story lab", message);
    }
  }
}

static void (*story_lab_update_pass_original)(void *, void *, const void *, const void *);

static const void *mini_story_lab_stats_player(const void *stats) {
  const uint32_t member = __atomic_load_n(&story_lab_member, __ATOMIC_ACQUIRE);
  if (!stats || !mini_story_lab_active() || !__atomic_load_n(&story_lab_played, __ATOMIC_ACQUIRE) ||
      member >= 40u || !pause_stats_player || !pause_player_data) return NULL;
  return pause_stats_player(stats, 0u, member);
}

static void mini_story_lab_snapshot_passes(const void *player) {
  const uint32_t completed = pause_player_data(player, 0x17u, 5u);
  uint32_t cached = __atomic_load_n(&story_lab_stats[MINI_STORY_PASSES], __ATOMIC_RELAXED);
  while (cached < completed && !__atomic_compare_exchange_n(
      &story_lab_stats[MINI_STORY_PASSES], &cached, completed, true,
      __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}

static void mini_story_lab_update_pass(void *record, void *stats, const void *registry, const void *event) {
  story_lab_update_pass_original(record, stats, registry, event);
  // Read the native total before its write copy is released. A later HUD read
  // can still expose an older published copy, so both paths retain the maximum.
  const void *player = mini_story_lab_stats_player(stats);
  if (player) mini_story_lab_snapshot_passes(player);
}

static void mini_story_lab_stats_snapshot(const void *stats) {
  const void *player = mini_story_lab_stats_player(stats);
  if (!player) return;
  mini_story_lab_snapshot_passes(player);
  __atomic_store_n(&story_lab_stats[MINI_STORY_TACKLES], pause_player_data(player, 0x32u, 5u), __ATOMIC_RELAXED);
  __atomic_store_n(&story_lab_stats[MINI_STORY_SHOTS], pause_player_data(player, 0x11u, 5u), __ATOMIC_RELAXED);
  __atomic_store_n(&story_lab_stats[MINI_STORY_GOALS], pause_player_data(player, 0u, 5u), __ATOMIC_RELAXED);
}

static void mini_story_match_result(uint32_t home_goals, uint32_t away_goals, int score_ready) {
  if (!story_lab_career || !competition_frontend_story_active()) return;
  const int played = __atomic_load_n(&story_lab_played, __ATOMIC_ACQUIRE);
  if (!played && story_lab_fixture.starter) return;
  uint32_t shootout_winner = 0u;
  if (home_goals == away_goals && mini_story_knockout_active()) {
    if (!score_ready) return;
    const unsigned home_pk = __atomic_load_n(&pause_penalty_scores[0], __ATOMIC_RELAXED);
    const unsigned away_pk = __atomic_load_n(&pause_penalty_scores[1], __ATOMIC_RELAXED);
    if (home_pk == away_pk) return;
    shootout_winner = home_pk > away_pk ? story_lab_fixture.home : story_lab_fixture.away;
  }
  uint16_t actions[MINI_STORY_ACTION_COUNT] = {0};
  for (unsigned i = 0; played && i < MINI_STORY_ACTION_COUNT; ++i) {
    const uint32_t count = __atomic_load_n(&story_lab_stats[i], __ATOMIC_RELAXED);
    actions[i] = count <= UINT16_MAX ? count : UINT16_MAX;
  }
  competition_frontend_story_result(story_lab_fixture.home, story_lab_fixture.away,
      home_goals, away_goals, shootout_winner,
      played ? __atomic_load_n(&story_lab_entry, __ATOMIC_ACQUIRE) : 0u, actions);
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

const void *pes_story_camera_env(const uint8_t *env, const uint8_t *match,
                                const uint8_t *cursor, void *camera) {
  if (!env) return env;
  const StoryLabPhase phase = mini_story_lab_phase();
  uint8_t type = 5u, target = 0u;
  if (phase == STORY_LAB_PLAYER) {
    const uint32_t slot = story_lab_cursor_slot;
    if (!match || !cursor || slot >= 24u) return env;
    const uint32_t actor = mini_footballer_read(cursor + slot * 0xa0u, 0x24u);
    if (actor >= 11u || !match[0x1708u + actor] ||
        !mini_story_lab_cursor_has_player(cursor, actor)) return env;
    type = 8u;
    target = 1u;
    if (mini_story_lab_first_entry_note(STORY_ENTRY_CAMERA_REQUESTED))
      scene_runtime_note("mini story lab", "PLAYER camera requested from the native camera selector");
    if (camera && !(__atomic_load_n(&story_lab_entry_notes, __ATOMIC_RELAXED) & STORY_ENTRY_CAMERA_ACTIVE) &&
        story_lab_camera_plugin_id(camera) == type && mini_story_lab_first_entry_note(STORY_ENTRY_CAMERA_ACTIVE))
      scene_runtime_note("mini story lab", "PLAYER camera active (native plugin 8)");
  } else if (phase != STORY_LAB_OUT) {
    return env;
  }
  if (env[0x44u] == type && env[0x45u] == target) return env;

  // CameraControl's frame keeps this pointer private. Its native ReadUnlock
  // still references the actual MatchEnv, so no registry or pad state changes.
  static __thread _Alignas(16) uint8_t camera_env[0x90];
  memcpy(camera_env, env, sizeof(camera_env));
  camera_env[0x44u] = type;
  camera_env[0x45u] = target;
  return camera_env;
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
    {0x3814300u,16u,0x28be3e2cu}, {0x629bf98u,3260u,0x28d7da3au},
    {0x3910be0u,16u,0xb1b64ea3u}, {0x61f70fcu,548u,0x88ac4428u},
    {0x38a1850u,16u,0x3db1bad5u}, {0x62508b0u,1512u,0xd5df9200u},
    {0x6237d0cu,640u,0x73a496c1u}, {0x61eb054u,1352u,0xfccd1547u},
    {0x68131b4u,308u,0x5da7dfd1u}, {0x6809000u,56u,0xd368fa6du},
    {0x6808fb0u,80u,0x775bf532u}, {0x683ac70u,56u,0x035f6fedu},
    {0x681d198u,36u,0x6e3964f4u}, {0x67e5930u,36u,0xa4b2b855u},
    {0x67e58a0u,36u,0x29ba246cu},
    {0x6812ba4u,28u,0x25849f62u}, {0x6800d94u,100u,0xca91edb3u},
    {0x6800b88u,156u,0xfd51ea3cu}, {0x66b4b78u,220u,0x2df9c03bu},
    {0x67d59ecu,236u,0x15a2e8bau}, {0x67d4a18u,2396u,0x41cbfaa3u},
    {0x67d40b4u,2404u,0xae7d7dcau}, {0x66b42b4u,48u,0xe76bdf17u},
  };
  if (!mini_soccer_footballer_available()) return;
  for (unsigned i = 0; i < sizeof(pins)/sizeof(pins[0]); ++i)
    if (!mini_story_lab_guard(module, pins[i].address, pins[i].size, pins[i].hash)) return;
  const uintptr_t rx = (uintptr_t)module->load_virtbase;
  story_lab_team_update_original = (void *)(rx + 0x629bf98u);
  story_lab_flow_timer_original = (void *)(rx + 0x61f70fcu);
  story_lab_cursor_update_original = (void *)(rx + 0x62508b0u);
  story_lab_can_change = (void *)(rx + 0x68131b4u);
  story_lab_add_reserve = (void *)(rx + 0x6809000u);
  story_lab_is_selected = (void *)(rx + 0x6808fb0u);
  story_lab_minute = (void *)(rx + 0x683ac70u);
  story_lab_energy = (void *)(rx + 0x681d198u);
  story_lab_player_info = (void *)(rx + 0x67e5930u);
  story_lab_order_member = (void *)(rx + 0x6812ba4u);
  story_replay_latch_verified = mini_story_lab_guard(module, 0x7c98ffcu, 228u, 0xf207cd86u) &&
      mini_story_lab_guard(module, 0x7c9bd78u, 480u, 0x71be81ccu);
  story_lab_clock_verified = mini_story_lab_guard(module, 0x7beacf0u, 336u, 0xd544e918u) &&
      mini_story_lab_guard(module, 0x682a654u, 100u, 0xecd560abu);
  hook_arm64((uintptr_t)module->load_base + 0x3814300u, (uintptr_t)mini_story_lab_team_update);
  hook_arm64((uintptr_t)module->load_base + 0x3910be0u, (uintptr_t)mini_story_lab_flow_timer);
  hook_arm64((uintptr_t)module->load_base + 0x38a1850u, (uintptr_t)mini_story_lab_cursor_update);
  if (mini_story_lab_guard(module, 0x38d4630u, 16u, 0x95b6f6d8u)) {
    story_lab_update_pass_original = (void *)(rx + 0x67d4a18u);
    hook_arm64((uintptr_t)module->load_base + 0x38d4630u, (uintptr_t)mini_story_lab_update_pass);
    scene_runtime_note("mini story quest", "native completed-pass writer installed");
  }
  if (mini_story_lab_guard(module, 0x38c9eb0u, 16u, 0xf2cb37a1u) &&
      mini_story_lab_guard(module, 0x61f04a8u, 332u, 0xafd78a06u)) {
    story_lab_member_change_original = (void *)(rx + 0x61f04a8u);
    hook_arm64((uintptr_t)module->load_base + 0x38c9eb0u, (uintptr_t)mini_story_lab_member_change);
  }
  if (mini_story_lab_guard(module, 0x6653214u, 2928u, 0x247bc6f1u) &&
      mini_story_lab_guard(module, 0x61ea564u, 44u, 0xcc2a02a5u) &&
      mini_story_lab_guard(module, 0x7b1d8c0u, 24u, 0xa9d16989u)) {
    story_lab_camera_plugin_id = (void *)(rx + 0x7b1d8c0u);
    story_lab_camera_env_resume = rx + 0x66533c0u;
    story_lab_camera_env_registered = rx + 0x6653404u;
    hook_arm64((uintptr_t)module->load_base + 0x66533b0u,
        (uintptr_t)pes_story_camera_env_hook);
  } else {
    scene_runtime_note("mini story lab", "live camera handoff unavailable on this runtime");
  }
  competition_frontend_story_set_bench_test(1);
  scene_runtime_note("mini story lab", "native TeamAI, Flow timer and P1 cursor writer hooks installed");
}
