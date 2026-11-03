#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int active = 1, two_player, armed = 1;
static uint32_t configured = 6;
static int cpu_calls, command_calls, level_calls, cost_calls;
static unsigned char registry[0x400], cursors[24 * 0xa0];
static unsigned char home_ai[0xa2a0], away_ai[0xa2a0], unknown_ai[0xa2a0];
static void *registry_pointer = registry;
static char last_message[256];
static void scene_runtime_note(const char *topic, const char *text) {
  (void)topic;
  snprintf(last_message, sizeof(last_message), "%s", text);
}
static int pes_controller_native_pad_lab_active(void) { return active; }
static int pes_controller_native_pad_lab_two_player(void) { return active && two_player; }
#define COM_DEFENCE_HOST_TEST
#define COM_DEFENCE_LOCAL_ARMED() (armed)
#define COM_DEFENCE_CONFIGURED_LEVEL() (configured)
#include "../source/com_defence.inc"

static void put32(void *p, unsigned off, uint32_t v) {
  memcpy((unsigned char *)p + off, &v, 4);
}
static void native_cpu(void *p, int cpu) {
  assert(cpu == 1);
  unsigned char *c = p;
  ++cpu_calls;
  c[0xc] = 1; c[3] = 1; c[4] = 0; c[0xd] = 1; c[5] = 0;
  put32(c, 0x18, 32); put32(c, 0x10, UINT32_MAX);
}
static void *get_registry(void) { return registry_pointer; }
static void native_command(void *self, void *data, const void *input, int enabled) {
  assert(self == (void *)1 && data == (void *)2 && input && enabled == 7);
  ++command_calls;
}
static void native_level(void *p, uint32_t level, uint32_t side) {
  (void)side;
  ++level_calls;
  put32(p, 0xa294, level);
}
static void native_cost(void *p, int value) {
  ++cost_calls;
  ((unsigned char *)p)[0xa29c] = (unsigned)value & 1u;
}
static void reset(void) {
  active = armed = 1; two_player = 0;
  cpu_calls = command_calls = level_calls = cost_calls = 0;
  memset(registry, 0, sizeof(registry));
  memset(home_ai, 0, sizeof(home_ai));
  memset(away_ai, 0, sizeof(away_ai));
  memset(unknown_ai, 0, sizeof(unknown_ai));
  memset(cursors, 0, sizeof(cursors));
  for (unsigned i = 0; i < 24; ++i) {
    unsigned char *c = cursors + i * 0xa0;
    c[0] = 1; c[1] = (unsigned char)i;
    put32(c, 0x10, UINT32_MAX); put32(c, 0x18, 32); put32(c, 0x20, 255);
  }
  void *info = cursors;
  memcpy(registry + 0x310, &info, sizeof(info));
  registry_pointer = registry;
  com_defence_change_cpu = native_cpu;
  com_defence_registry = get_registry;
  com_defence_command_original = native_command;
  com_defence_level_original = native_level;
  com_defence_cost_original = native_cost;
  com_defence_installed = 1;
  com_defence_prepare_match();
}
static void test_ownership(void) {
  reset();
  unsigned char *home = cursors + 3 * 0xa0, *away = cursors + 5 * 0xa0;
  memset(home, 0x44, 0xa0); home[0] = 0;
  memset(away, 0x55, 0xa0); away[0] = 2; away[0xd] = 1;
  put32(away, 0x10, UINT32_MAX); put32(away, 0x18, 0); put32(away, 0x20, 15);
  unsigned char before[sizeof(cursors)];
  memcpy(before, cursors, sizeof(before));
  com_defence_cursor_info_ready(cursors);
  assert(cpu_calls == 1);
  for (unsigned i = 0; i < sizeof(cursors); ++i) {
    unsigned o = i - 5 * 0xa0;
    if (o == 3 || o == 4 || o == 5 || o == 12 || o == 13 ||
        (o >= 16 && o < 20) || (o >= 24 && o < 28)) continue;
    assert(before[i] == cursors[i]);
  }
  assert(com_defence_u32(away, 0x18) == 32 && com_defence_u32(away, 0x20) == 15);
  com_defence_cursor_info_ready(cursors);
  assert(cpu_calls == 1); /* Idempotent: don't keep marking CPU state dirty. */
  for (unsigned gate = 0; gate < 4; ++gate) {
    put32(away, 0x18, 1);
    active = gate != 0; two_player = gate == 1; armed = gate != 2;
    com_defence_installed = gate != 3;
    memcpy(before, cursors, sizeof(before));
    com_defence_cursor_info_ready(cursors);
    assert(cpu_calls == 1 && !memcmp(before, cursors, sizeof(before)));
  }
}
static void test_later_command_boundary(void) {
  reset();
  unsigned char input[0x40] = {0};
  put32(input, 0x28, 5);
  unsigned char *away = cursors + 5 * 0xa0;
  away[0] = 2; put32(away, 0x18, 1); put32(away, 0x20, 21);
  com_defence_command((void *)1, (void *)2, input, 7);
  assert(command_calls == 1 && cpu_calls == 1 && com_defence_u32(away, 0x20) == 21);
  put32(away, 0x18, 2); /* Rebuilt/changed cursor during the match. */
  com_defence_command((void *)1, (void *)2, input, 7);
  assert(command_calls == 2 && cpu_calls == 2);
  put32(input, 0x28, 24);
  com_defence_command((void *)1, (void *)2, input, 7);
  assert(command_calls == 3 && cpu_calls == 2);
  put32(input, 0x28, 5); registry_pointer = NULL;
  com_defence_command((void *)1, (void *)2, input, 7);
  assert(command_calls == 4 && cpu_calls == 2);
  registry_pointer = registry; two_player = 1; put32(away, 0x18, 3);
  com_defence_command((void *)1, (void *)2, input, 7);
  assert(command_calls == 5 && cpu_calls == 2 && com_defence_u32(away, 0x18) == 3);
  two_player = 0; away[0] = 0;
  com_defence_command((void *)1, (void *)2, input, 7);
  assert(command_calls == 6 && cpu_calls == 2);
}
static void test_difficulty_and_generation(void) {
  reset();
  for (unsigned level = 0; level <= 6; ++level) {
    configured = level;
    com_defence_level(home_ai, 500, 0);
    com_defence_level(away_ai, level * 100, 1);
    com_defence_cost(home_ai, 1);
    com_defence_cost(away_ai, 1);
    assert(home_ai[0xa29c] == 1 && away_ai[0xa29c] == 0);
    assert(com_defence_u32(away_ai, 0xa294) == level * 100);
    assert(com_defence_u32(home_ai, 0xa294) == 500);
  }
  com_defence_report_count = 0;
  com_defence_cost(away_ai, 1);
  assert(strstr(last_message, "configured=6 stored=600 effective=600 cost_requested=1 cost_applied=0"));
  assert(level_calls == 14 && cost_calls == 15);
  for (int value = 0; value < 4; ++value) {
    com_defence_cost(unknown_ai, value);
    assert(unknown_ai[0xa29c] == (value & 1));
  }
  com_defence_prepare_match();
  com_defence_cost(away_ai, 1);
  assert(away_ai[0xa29c] == 1); /* Old pointer is not a new fixture's proof. */
  com_defence_level(away_ai, 400, 1);
  com_defence_level(away_ai, 500, 0);
  com_defence_cost(away_ai, 1);
  assert(away_ai[0xa29c] == 1);
  com_defence_prepare_match();
  com_defence_level(away_ai, 500, 0);
  com_defence_level(away_ai, 400, 1);
  com_defence_cost(away_ai, 1);
  assert(away_ai[0xa29c] == 1); /* Either ordering must reject an alias. */
  for (unsigned gate = 0; gate < 3; ++gate) {
    reset();
    com_defence_level(away_ai, 600, 1);
    active = gate != 0; two_player = gate == 1; armed = gate != 2;
    com_defence_cost(away_ai, 1);
    assert(away_ai[0xa29c] == 1);
    com_defence_level(away_ai, 200, 1);
    assert(!com_defence_team_ai[1]);
  }
}
int main(void) {
  test_ownership(); test_later_command_boundary(); test_difficulty_and_generation();
  puts("COM defence v130: pass");
  return 0;
}
