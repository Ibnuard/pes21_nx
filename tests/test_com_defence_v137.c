/* Current production pressure and v137 cover regressions. Use genuinely
 * separate native Copy payloads: setter/AI writes must not alias player reads. */
#define main previous_regressions
#include "test_com_defence_v131.c"
#undef main

static unsigned char moves[22][0x570], team_input[0x50], player_input[0x50];
static float ball_position[3];
static uint32_t carrier = 4, native_primary = 18, native_action = 51;
static unsigned setters, clears, team_calls, conversions, cover_calls, nesting;
static int native_conversion = 1, allow_selection = 1, normalize;
static unsigned char constants[0x90];
static float support_goal_x;
static void fword(void *p, unsigned off, float v) { memcpy((char *)p + off, &v, 4); }
static void place(unsigned p, float x, float z) { fword(moves[p], 0x55c, x); fword(moves[p], 0x564, z); }
static const void *move(const void *g, uint32_t p) { assert(g == global); return p < 22 ? moves[p] : NULL; }
static uint32_t owner(const void *g, int kind) { assert(g == team_input && kind == 0); return carrier; }
static const float *ball(const void *p) { assert(p == ball_position); return ball_position; }
static void action(void *t, uint32_t order, uint32_t kind) {
  assert(t == write_away && order < 11 && (kind == 58 || kind == 52)); ++setters;
  word(t, 0xa2a0 + order * 4, kind);
}
static void clear(void *t, uint32_t order) {
  assert(t == write_away && order < 11); ++clears; word(t, 0xa2a0 + order * 4, 0);
}
static void matchup(void *s, const void *i, void *t) {
  assert(s == (void *)123 && i == team_input && t == write_away);
  if (allow_selection) {
    /* Model the native ordinary first-marker arbitration. Its real body and
     * animation gates are executed separately in test_com_selection_v139.py. */
    for (unsigned order = 0; order < 11; ++order) {
      if (allow_selection == 2 ||
          (com_defence_u32(t, 0x558 + order*4) == carrier && match_info[0x1708 + order + 11])) {
        const unsigned chosen = allow_selection == 2 ? native_primary : order + 11;
        word(t, 0x7c, chosen); word(t, 0xa2a0 + (chosen - 11)*4, 58);
        break;
      }
    }
  }
}
static void team_update(void *s, const void *i, void *t, int mode) {
  assert(s == (void *)123 && i == team_input && (t == write_away || t == write_home));
  assert(mode == 7); ++team_calls;
  if (t != write_away) return;
  const unsigned previous = com_defence_u32(t, 0x7c);
  if (previous >= 11 && previous < 22 && com_defence_u32(t, 0xa2a0 + (previous-11)*4) == 58)
    word(t, 0xa2a0 + (previous-11)*4, 0);
  word(t, 0x7c, 255);
  com_defence_matchup(s, i, t);
  if (normalize && com_defence_pressure_player < 22)
    word(t, 0xa2a0 + (com_defence_pressure_player-11)*4, normalize > 1 ? (unsigned)normalize : 52);
}
static int conversion(const void *g, const uint32_t *p) {
  assert(g == team_input && p); ++conversions; return native_conversion;
}
static uint32_t matchup_action(const void *i, const void *c) {
  assert(i == player_input && c == (void *)123); return native_action;
}
static void start(void) {
  setup(); setters = clears = team_calls = conversions = cover_calls = nesting = 0;
  native_conversion = allow_selection = 1; normalize = 0;
  carrier = 4; native_primary = 18; native_action = 51;
  memset(moves, 0, sizeof(moves)); memset(team_input, 0, sizeof(team_input));
  memset(ball_position, 0, sizeof(ball_position));
  for (unsigned p = 0; p < 22; ++p) { place(p, 40, 20); match_info[0x1708 + p] = 1; }
  place(4, 0, 0); place(15, -4, 0); place(16, -6, 0);
  for (unsigned i = 0; i < 11; ++i) word(away, 0xa2a0 + 4*i, 51);
  for (unsigned i = 0; i < 11; ++i) word(away, 0x558 + 4*i, 255);
  word(away, 0x558 + (native_primary - 11)*4, carrier);
  away[0x4c00] = 0; word(away, 0x78, 255); word(away, 0x7c, 255);
  memcpy(write_away, away, sizeof(away)); memcpy(write_home, home, sizeof(home));
  pointer(global, 0x90, ball_position); pointer(team_input, 0, team_input);
  memset(player_input, 0, sizeof(player_input));
  pointer(player_input, 0x38, team_input); word(player_input, 4, 15);
  com_defence_get_move = move; com_defence_get_carrier = owner;
  com_defence_get_ball_position = ball; com_defence_set_action = action;
  com_defence_clear_action = clear; com_defence_matchup_original = matchup;
  com_defence_matchup_action_original = matchup_action;
  com_defence_team_original = team_update; com_defence_convert_original = conversion;
  com_defence_get_goal = NULL;
}
static void tick(void) {
  memcpy(write_away, away, sizeof(away));
  com_defence_team((void *)123, team_input, write_away, 7);
  memcpy(away, write_away, sizeof(away)); /* native commit represented mechanically */
}
static void test_pressure(void) {
  start(); word(away, 0xa2bc, 58); memcpy(write_away, away, sizeof(away));
  unsigned char read_before[sizeof(away)]; memcpy(read_before, away, sizeof(away));
  normalize = 1;
  com_defence_team((void *)123, team_input, write_away, 7);
  assert(com_defence_pressure_player == 15 && com_defence_u32(write_away, 0x7c) == 15);
  assert(!memcmp(read_before, away, sizeof(away))); /* no mutation of read snapshot */
  assert(!com_defence_should_press(team_input, 15)); /* not published yet */
  memcpy(away, write_away, sizeof(away));
  assert(com_defence_u32(away, 0xa2b0) == 58 && com_defence_u32(away, 0xa2bc) == 0);
  assert(com_defence_u32(away, 0x78) == 255 && com_defence_should_press(team_input, 15));
  assert(com_defence_matchup_action(player_input, (void *)123) == 52);
  for (unsigned a = 0; a < 130; ++a) {
    native_action = a;
    assert(com_defence_matchup_action(player_input, (void *)123) == (a == 51 ? 52 : a));
  }
  uint32_t p = 15; assert(com_defence_convert(team_input, &p) == 0);
  p = 16; assert(com_defence_convert(team_input, &p) == 1);
  p = 4; assert(com_defence_convert(team_input, &p) == 1);
  p = 15; native_conversion = 0; assert(!com_defence_convert(team_input, &p)); native_conversion = 1;
  com_defence_team((void *)123, team_input, write_home, 7);
  assert(com_defence_pressure_player == 15);
  place(16, -3.99f, 0); tick(); assert(com_defence_pressure_player == 15);
  place(16, -2, 0); tick(); assert(com_defence_pressure_player == 16);
  carrier = 5; place(5, 0, 0); p = 16; assert(com_defence_convert(team_input, &p) == 1);
  tick(); assert(com_defence_pressure_carrier == 5);
  allow_selection = 0; tick(); assert(com_defence_pressure_player == UINT32_MAX);
  assert(com_defence_convert(team_input, &p) == 1);
  /* A later native Sand assignment is not restored to Matchup. */
  start(); normalize = 53; tick();
  assert(com_defence_u32(away, 0xa2b0) == 53 && !com_defence_should_press(team_input, 15));
  /* Publication lag plus a changed carrier cannot admit the older press. */
  start(); com_defence_team((void *)123, team_input, write_away, 7);
  carrier = 5; place(5, 0, 0); memcpy(away, write_away, sizeof(away));
  assert(!com_defence_should_press(team_input, 15));
  com_defence_prepare_match(); assert(com_defence_pressure_carrier == UINT32_MAX);
}
static void test_pressure_guards(void) {
  for (unsigned gate = 0; gate < 20; ++gate) {
    start();
    switch (gate) {
      case 0: armed = 0; break;
      case 1: active = 0; break;
      case 2: two_player = 1; break;
      case 3: word(match_info, 0x116c, 2); break;
      case 4: away[0x255] = 1; break;
      case 5: away[0xa29c] = 1; break;
      case 6: word(away, 0xa294, 601); break;
      case 7: live_away = foreign; break;
      case 8: com_defence_team_ai[0] = write_away; break;
      case 9: com_defence_prepare_match(); break;
      case 10: carrier = 15; break;
      case 11: carrier = 255; break;
      case 12: ball_position[1] = 3; break;
      case 13: ball_position[0] = 4; break;
      case 14: ball_position[2] = NAN; break;
      case 15: place(4, NAN, 0); break;
      case 16: match_info[0x1708 + 4] = 0; break;
      case 17: com_defence_installed = 0; break;
      case 18: pointer(global, 0x90, NULL); break;
      case 19: pointer(global, 0x4f0, NULL); break;
    }
    tick(); assert(!setters && team_calls == 1);
    assert(com_defence_pressure_player == UINT32_MAX);
  }
  const unsigned protected[] = {48,49,53,59,60,61,62,121};
  for (unsigned i = 0; i < sizeof(protected)/sizeof(*protected); ++i) {
    start(); word(away, 0xa2b0, protected[i]); place(16, 40, 20);
    tick(); assert(com_defence_pressure_player != 15);
    assert(com_defence_u32(away, 0xa2b0) == protected[i]);
  }
  const unsigned ordinary[] = {0,1,50,51,52,54,55,58};
  for (unsigned i = 0; i < sizeof(ordinary)/sizeof(*ordinary); ++i) {
    start(); word(away, 0xa2b0, ordinary[i]); tick(); assert(com_defence_pressure_player == 15);
  }
  for (unsigned gate = 0; gate < 6; ++gate) {
    start();
    switch (gate) {
      case 0: away[0x4c00 + 16] = 0; break;
      case 1: match_info[0x1708 + 15] = 0; break;
      case 2: cursors[0xd] = 0; break;
      case 3: place(15, NAN, 0); break;
      case 4: allow_selection = 0; break;
      case 5: pointer(owners[1], 0x18, (void *)123); break;
    }
    tick(); assert(com_defence_pressure_player != 15);
  }
  for (unsigned level = 0; level <= 600; level += 100) {
    start(); word(away, 0xa294, level); place(16, 40, 20);
    const float radius = com_defence_pressure_radius(level);
    place(15, radius - .1f, 0); tick(); assert(com_defence_should_press(team_input, 15));
    place(15, radius + .1f, 0); tick(); assert(!com_defence_should_press(team_input, 15));
  }
  /* Equal world distances in every quadrant and either attacking direction. */
  for (unsigned side = 0; side < 2; ++side) for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
    start(); away[0x254] = side;
    place(4, 10, -10); ball_position[0] = 10; ball_position[2] = -10;
    place(15, 20, 0); place(16, 10 + (quadrant&1 ? -2 : 2), -10 + (quadrant&2 ? -2 : 2));
    tick(); assert(com_defence_pressure_player == 16 && com_defence_should_press(team_input, 16));
  }
  start(); tick(); two_player = 1; uint32_t p = 15;
  assert(com_defence_convert(team_input, &p) == 1);
}
static void test_copy_guards(void) {
  for (unsigned gate = 0; gate < 13; ++gate) {
    start(); com_defence_team_views views;
    assert(com_defence_views(&views) && views.read[1] == away && views.write[1] == write_away);
    switch (gate) {
      case 0: pointer(global, 0x2ac0, NULL); break;
      case 1: word(owners[1], 0, 0); break;
      case 2: pointer(owners[1], 8, NULL); break;
      case 3: pointer(owners[1], 0x18, NULL); break;
      case 4: pointer(owners[1], 8, foreign); break;
      case 5: pointer(owners[1], 0x18, foreign); break;
      case 6: com_defence_team_ai[1] = (void *)123; break; /* retired pointer never read */
      case 7: pointer(owners[1], 8, home); live_away = home; break;
      case 8: pointer(owners[1], 0x18, write_home); com_defence_team_ai[1] = write_home; break;
      case 9: pointer(owners[1], 0x18, home); com_defence_team_ai[1] = home; break;
      case 10: pointer(owners[0], 8, write_away); live_home = write_away; break;
      case 11: live_home = foreign; break;
      case 12: pointer(owners[1], 0x18, away); com_defence_team_ai[1] = away; break;
    }
    assert(!com_defence_views(&views));
    tick(); assert(!setters);
  }
}

static com_defence_vector get_support_goal(const void *registry, uint32_t side) {
  assert(registry == team_input && side == 1u);
  return (com_defence_vector){support_goal_x, 0.0f, 0.0f};
}

static void start_support(float sign, float scale, unsigned level) {
  start();
  support_goal_x = sign * 52.5f * scale;
  com_defence_get_goal = get_support_goal;
  word(away, 0xa294, level);
  for (unsigned p = 11; p < 22; ++p) match_info[0x1708 + p] = p >= 15 && p <= 17;
  place(15, -sign * 2.0f * scale, 0);
  place(16, sign * 4.0f * scale, 1);
  place(17, sign * 10.0f * scale, 1);
  word(away, 0xa2a0 + 6u * 4u, 50u);
}

static void test_support_pressure(void) {
  const uint32_t support = 16u;
  for (unsigned flip = 0; flip < 2; ++flip) for (unsigned mini = 0; mini < 2; ++mini) {
    start_support(flip ? -1.0f : 1.0f, mini ? 0.6f : 1.0f, 600u);
    memcpy(write_away, away, sizeof(away));
    com_defence_team((void *)123, team_input, write_away, 7);
    assert(com_defence_u32(write_away, 0x7cu) == 15u);
    assert(com_defence_u32(write_away, 0xa2a0 + 5u * 4u) == 52u);
    assert(com_defence_u32(write_away, 0xa2a0 + 6u * 4u) == 50u);
    assert(com_defence_convert(team_input, &support) == 1); /* unpublished */
    memcpy(away, write_away, sizeof(away));
    assert(com_defence_convert(team_input, &support) == 0);
    carrier = 5u;
    place(5, 0, 0);
    assert(com_defence_convert(team_input, &support) == 1);
  }
  for (unsigned gate = 0; gate < 6; ++gate) {
    start_support(1.0f, 1.0f, 600u);
    switch (gate) {
      case 0: word(away, 0xa294, 400u); break;
      case 1: match_info[0x1708 + 17u] = 0; break;
      case 2: word(away, 0xa2a0 + 5u * 4u, 49u); break;
      case 3: word(away, 0xb748 + 5u * 4u, 43u); break;
      case 4: place(16, -5.0f, 1); break;
      case 5: two_player = 1; break;
    }
    tick();
    assert(com_defence_support == UINT32_MAX);
    assert(com_defence_u32(away, 0xa2a0 + 5u * 4u) != 52u);
  }
  start_support(1.0f, 1.0f, 500u);
  word(away, 0xa2a0 + 5u * 4u, 50u);
  tick();
  assert(com_defence_convert(team_input, &support) == 0);
  com_defence_prepare_match();
  assert(com_defence_support == UINT32_MAX);
}
static void test_all_position_nomination(void) {
  /* An unmarked HOME back with a closer COM CF/SS/winger/midfielder. All
   * outfield roles are eligible; old permanent marks must remain identical. */
  for (unsigned role = 1; role <= 12; ++role) {
    start();
    for (unsigned order = 0; order < 11; ++order) word(away, 0x558 + 4*order, 7);
    word(away, 0x4c00 + 10*4, role); word(away, 0xa2a0 + 10*4, 1);
    place(4, -40, 10); ball_position[0] = -40; ball_position[2] = 10;
    place(21, -37, 10); place(15, -28, 10); place(16, -25, 10);
    unsigned char original_marks[44]; memcpy(original_marks, away + 0x558, sizeof(original_marks));
    tick();
    assert(com_defence_pressure_player == 21 && com_defence_u32(away, 0x7c) == 21);
    assert(!memcmp(original_marks, away + 0x558, sizeof(original_marks)));
    assert(com_defence_selection_ticks == 1 && com_defence_unmarked_ticks == 1 && com_defence_selected_ticks == 1);
    word(player_input, 4, 21);
    assert(com_defence_matchup_action(player_input, (void *)123) == 52);
    uint32_t p = 21; assert(!com_defence_convert(team_input, &p));
    assert(com_defence_command_ticks == 1 && com_defence_press_ticks == 1);
    /* The ball switches to a HOME midfielder; the nearby COM midfielder
     * takes over, including after the attacking direction changes. */
    carrier = 6; place(6, 10, -15); ball_position[0] = 10; ball_position[2] = -15;
    place(17, 12, -15); word(away, 0x4c00 + 6*4, 6); away[0x254] = (unsigned char)-1;
    tick(); assert(com_defence_pressure_player == 17);
    assert(!memcmp(original_marks, away + 0x558, sizeof(original_marks)));
  }
  /* Native early exits and a different scripted choice cannot be replaced
   * by the temporary nomination, and every marker is still restored. */
  for (int mode = 0; mode <= 2; mode += 2) {
    start(); allow_selection = mode;
    unsigned char original_marks[44]; memcpy(original_marks, away + 0x558, sizeof(original_marks));
    tick(); assert(com_defence_pressure_player == UINT32_MAX);
    assert(!memcmp(original_marks, away + 0x558, sizeof(original_marks)));
    assert(com_defence_u32(away, 0x7c) == (mode ? native_primary : 255));
  }
  /* Real native protection exits keep the prior primary/action unchanged.
   * That retained identity must not be mistaken for a fresh admission. */
  start(); tick(); assert(com_defence_pressure_player == 15);
  allow_selection = 0;
  com_defence_matchup((void *)123, team_input, write_away);
  assert(com_defence_pressure_player == UINT32_MAX);
  assert(com_defence_u32(write_away, 0x7c) == 15);
  assert(com_defence_u32(write_away, 0xa2b0) == 58);
  assert(!com_defence_should_press(team_input, 15));
  allow_selection = 1;
  com_defence_matchup((void *)123, team_input, write_away);
  assert(com_defence_pressure_player == 15);
  /* The logged decision chain also works when COM has no CursorData. */
  start(); word(cursors, 0x20, UINT32_MAX); tick();
  assert(com_defence_matchup_action(player_input, (void *)123) == 52);
  assert(com_defence_selected_ticks == 1 && com_defence_press_ticks == 1);
  const unsigned logged = messages;
  assert(com_defence_action(player_data, (void *)1, player_input, (void *)2, NULL, (void *)3) == 51);
#ifdef PERF_TRACE
  assert(messages == logged + 1 && strstr(last, "cursor=0") && strstr(last, "action=51"));
#else
  assert(messages == logged);
#endif
  com_defence_prepare_match();
  assert(!com_defence_selection_ticks && !com_defence_selected_ticks && !com_defence_press_ticks);
}
static void cover_native(void *self, const void *input, void *t) {
  assert(self == (void *)123 && input == team_input); ++cover_calls;
  const void *result = com_defence_cover_data(0x6376f58, 186, constants);
  if (t == write_home) { assert(result == constants); return; }
  assert(t == write_away && result == com_defence_cover_scope && result != constants);
  assert(com_defence_f32(result, 0x88) == 2 && com_defence_f32(constants, 0x88) == 5);
  unsigned char expect[0x90]; memcpy(expect, constants, sizeof(expect)); fword(expect, 0x88, 2);
  assert(!memcmp(result, expect, sizeof(expect)));
  if (!nesting) {
    nesting = 1; void *saved = com_defence_cover_scope;
    com_defence_cover(self, input, write_home); assert(com_defence_cover_scope == saved);
    com_defence_cover(self, input, write_away); assert(com_defence_cover_scope == saved);
    nesting = 0;
  }
}
static void test_cover(void) {
  start(); com_defence_cover_original = cover_native;
  com_defence_cover_caller = 0x6376f58;
  for (unsigned i = 0; i < sizeof(constants); ++i) constants[i] = (unsigned char)i;
  fword(constants, 0x88, 5);
  assert(com_defence_cover_data(0x6376f58, 186, constants) == constants);
  com_defence_cover((void *)123, team_input, write_away);
  assert(cover_calls == 3 && !com_defence_cover_scope);
  com_defence_cover_copy copy; com_defence_cover_scope = &copy;
  assert(com_defence_cover_data(0x6376f54, 186, constants) == constants);
  assert(com_defence_cover_data(0x6376f58, 15, constants) == constants);
  assert(!com_defence_cover_data(0x6376f58, 186, NULL));
  fword(constants, 0x88, 3); assert(com_defence_cover_data(0x6376f58, 186, constants) == constants);
  com_defence_cover_scope = NULL;
}
int main(void) {
  previous_regressions(); test_pressure(); test_pressure_guards(); test_copy_guards(); test_cover();
  test_all_position_nomination();
  test_support_pressure();
  puts("COM defence v137: pass; v138 copied teams and synchronized primary: pass"); return 0;
}
