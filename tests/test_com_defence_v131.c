#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int armed = 1, active = 1, two_player;
static unsigned char global[0x5000], match_info[0x2000], cursors[24 * 0xa0];
static unsigned char home[0xc000], away[0xc000], foreign[0xc000], player_data[0x20];
static unsigned char write_home[0xc000], write_away[0xc000], owners[2][0x40];
static void *live_home = home, *live_away = away;
static unsigned main_calls, action_calls, cpu_calls, messages;
static int expected_cpu = 1;
static char last[200];
static int pes_controller_native_pad_lab_active(void) { return active; }
static int pes_controller_native_pad_lab_two_player(void) { return two_player; }
static void scene_runtime_note(const char *topic, const char *message) {
  (void)topic; ++messages; snprintf(last, sizeof(last), "%s", message);
}
#define COM_DEFENCE_HOST_TEST
#define COM_DEFENCE_LOCAL_ARMED() (armed)
#define COM_DEFENCE_CONFIGURED_LEVEL() (6u)
#include "../source/com_defence.inc"

static void word(void *p, unsigned off, uint32_t value) { memcpy((char *)p + off, &value, 4); }
static void pointer(void *p, unsigned off, void *value) { memcpy((char *)p + off, &value, sizeof(value)); }
static void *registry(void) { return global; }
static void *team(const void *p, uint32_t side) { assert(p == global); return side ? live_away : live_home; }
static uint32_t lookup(const void *info, uint32_t player) {
  assert(info == cursors);
  for (unsigned i = 0; i < 24; ++i)
    if (com_defence_u32(cursors + i * 0xa0, 0x20) == player) return i;
  return 24;
}
static void change(void *cursor, int value) {
  assert(value == 1); ++cpu_calls;
  ((uint8_t *)cursor)[0xd] = 1;
  word(cursor, 0x10, UINT32_MAX); word(cursor, 0x18, 32);
}
static void main_native(void *player, void *info) {
  assert(player == player_data && info == (void *)123);
  ++main_calls;
  assert(cursors[0xd] == expected_cpu);
}
static uint32_t action_native(void *p, uint32_t *c, const void *input,
    void *out, const void *pad, void *info) {
  assert(p == player_data && c == (void *)1 && input && out == (void *)2 && info == (void *)3);
  (void)pad; ++action_calls; return 51;
}
static void setup(void) {
  armed = active = 1; two_player = 0; expected_cpu = 1;
  main_calls = action_calls = cpu_calls = messages = 0;
  memset(global, 0, sizeof(global)); memset(match_info, 0, sizeof(match_info));
  memset(cursors, 0, sizeof(cursors)); memset(home, 0, sizeof(home)); memset(away, 0, sizeof(away));
  for (unsigned i = 0; i < 24; ++i) word(cursors + i * 0xa0, 0x20, UINT32_MAX);
  word(cursors, 0x20, 15); cursors[0] = 2; cursors[0xd] = 1;
  word(cursors, 0x10, UINT32_MAX); word(cursors, 0x18, 32);
  pointer(global, 0x310, cursors); pointer(global, 0x4f0, match_info);
  word(match_info, 0x116c, 1); word(player_data, 0x18, 15);
  for (unsigned i = 0; i < 11; ++i) away[0x4c00 + i * 4] = 2;
  word(away, 0xa294, 600);
  live_home = home; live_away = away;
  memset(owners, 0, sizeof(owners));
  for (unsigned side = 0; side < 2; ++side) {
    word(owners[side], 0, 1);
    pointer(owners[side], 8, side ? away : home);
    pointer(owners[side], 0x18, side ? write_away : write_home);
    pointer(global, 0x2a70 + side * 0x50, owners[side]);
  }
  com_defence_registry = registry; com_defence_get_team_ai = team;
  com_defence_get_cursor = lookup; com_defence_change_cpu = change;
  com_defence_player_main_original = main_native;
  com_defence_action_original = action_native;
  com_defence_installed = 1; com_defence_prepare_match();
  com_defence_team_ai[0] = write_home; com_defence_team_ai[1] = write_away;
  com_defence_delay_callers[0] = 0x6711c24;
  com_defence_delay_callers[1] = 0x6711dd4;
}
static void test_admission(void) {
  setup(); cursors[0xd] = 0; word(cursors, 0x18, 1); word(cursors, 0x10, 0);
  unsigned char before[sizeof(cursors)]; memcpy(before, cursors, sizeof(before));
  com_defence_player_main(player_data, (void *)123);
  assert(cpu_calls == 1 && main_calls == 1);
  assert(com_defence_u32(cursors, 0x20) == 15);
  assert(!memcmp(before + 0xa0, cursors + 0xa0, sizeof(cursors) - 0xa0));
  com_defence_player_main(player_data, (void *)123);
  assert(cpu_calls == 1 && main_calls == 2);
  unsigned char input[0x50] = {0}; word(input, 4, 15);
  for (unsigned i = 0; i < 50; ++i)
    assert(com_defence_action(player_data, (void *)1, input, (void *)2, (void *)(uintptr_t)(i & 1), (void *)3) == 51);
  assert(action_calls == 50);
#ifdef PERF_TRACE
  assert(messages == 13); /* repair + 12 transitions */
#else
  assert(messages == 0); /* no live SD logging */
#endif
  com_defence_prepare_match();
  assert(!com_defence_team_ai[0] && !com_defence_team_ai[1]);
  assert(!com_defence_admission_reports && !com_defence_distance_reports);
}
static void test_guards(void) {
  for (unsigned gate = 0; gate < 15; ++gate) {
    setup(); cursors[0xd] = 0; expected_cpu = 0;
    switch (gate) {
    case 0: armed = 0; break;
    case 1: active = 0; break;
    case 2: two_player = 1; break;
    case 3: com_defence_installed = 0; break;
    case 4: word(player_data, 0x18, 4); break;
    case 5: word(player_data, 0x18, 22); break;
    case 6: away[0x4c00 + 4 * 4] = 0; break;
    case 7: away[0x255] = 1; break;
    case 8: word(match_info, 0x116c, 2); word(match_info, 0x1534, 1); break;
    case 9: com_defence_team_ai[0] = away; break;
    case 10: live_away = foreign; break;
    case 11: live_home = foreign; break;
    case 12: cursors[6] = 1; break;
    case 13: cursors[0] = 0; break;
    case 14: com_defence_prepare_match(); break;
    }
    com_defence_player_main(player_data, (void *)123);
    assert(main_calls == 1 && cpu_calls == 0);
    assert(com_defence_delay_distance(0x6711c24, com_defence_u32(player_data, 0x18), 3, 4) == 4);
  }
}
static void test_distance(void) {
  setup();
  for (unsigned level = 0; level <= 600; ++level) {
    word(away, 0xa294, level);
    for (unsigned cut = 2; cut <= 3; ++cut) {
      assert(com_defence_delay_distance(0x6711c24, 15, cut, 4) == 2);
      assert(com_defence_delay_distance(0x6711dd4, 15, cut, 7) == 3.5f);
    }
  }
#ifdef PERF_TRACE
  assert(messages == 2); /* bounded once per fixture */
#else
  assert(messages == 0);
#endif
  word(away, 0xa294, 600);
  assert(com_defence_delay_distance(0x6711dd4, 15, 3, 0.5f) == .25f);
  assert(com_defence_delay_distance(0x6711dd4, 15, 3, 32) == 16);
  const float untouched[] = {-1, 0, .49f, 33, INFINITY, -INFINITY};
  for (unsigned i = 0; i < sizeof(untouched)/sizeof(*untouched); ++i)
    assert(com_defence_delay_distance(0x6711dd4, 15, 3, untouched[i]) == untouched[i]);
  assert(isnan(com_defence_delay_distance(0x6711dd4, 15, 3, NAN)));
  for (unsigned cut = 0; cut < 8; ++cut) {
    if (cut == 2 || cut == 3) continue;
    assert(com_defence_delay_distance(0x6711dd4, 15, cut, 4) == 4);
  }
  assert(com_defence_delay_distance(0, 15, 3, 4) == 4);
  assert(com_defence_delay_distance(0x6711dd8, 15, 3, 4) == 4);
  word(away, 0xa294, 601);
  assert(com_defence_delay_distance(0x6711dd4, 15, 3, 4) == 4);
  word(away, 0xa294, 600); away[0xa29c] = 1;
  assert(com_defence_delay_distance(0x6711dd4, 15, 3, 4) == 4);
  away[0xa29c] = 0; cursors[0xd] = 0;
  assert(com_defence_delay_distance(0x6711dd4, 15, 3, 4) == 4);
  word(cursors, 0x20, UINT32_MAX); /* non-selected native CPU is valid too */
  assert(com_defence_delay_distance(0x6711dd4, 15, 3, 4) == 2);
}
int main(void) {
  test_admission(); test_guards(); test_distance();
  puts("COM defence v131: pass"); return 0;
}
