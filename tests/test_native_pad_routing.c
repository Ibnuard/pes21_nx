// Host tests execute the SAME adapter compiled into the Switch NRO.
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../source/ue4_hooks.h"
#define NATIVE_PAD_LAB_HOST_TEST
static int active;
static int two_player;
static uint64_t cobra_pad_input;
static uint32_t cobra_pad_connected;
static uint64_t cobra_pad_input_p2;
static uint32_t cobra_pad_connected_p2;
int pes_controller_native_pad_lab_active(void) { return active; }
int pes_controller_native_pad_lab_two_player(void) {
  return active && two_player;
}
#define NATIVE_SKILL_CONTROLS_HOST_TEST
#include "../source/native_skill_controls.inc"
#include "../source/native_pad_lab.inc"

static _Alignas(8) unsigned char list[0x3f00], before[sizeof(list)];
static _Alignas(8) unsigned char input[0x80], cursor[0xa0];
static unsigned char expected_routed_cursor[0xa0];
static int check_routed_cursor;
static _Alignas(8) unsigned char cursor_info[24 * 0xa0];
static uintptr_t objects[97];
static uint32_t history[5], history_p2[5];
static void *accessor, *original_input_unit;
static int calls, sample_calls, prime_calls;
static uint32_t expected_previous = 61;
static struct { uintptr_t vptr; uint32_t key; } live_objects[3];
int cobra_pad_prime_native_port(uint32_t port) {
  assert(port <= 1);
  prime_calls++;
  return 1;
}

static void stock_list(void *p, const void *in, uint32_t previous, uint32_t context) {
  assert(p == list && in == input && previous == expected_previous && context == 7);
  if (check_routed_cursor)
    assert(!memcmp(cursor, expected_routed_cursor, sizeof(cursor)));
  const uint32_t player = *(const uint32_t *)(input + 0x24);
  if (active && *(void **)(input + 0x08) &&
      (player < 11 || two_player))
    assert(accessor == (player < 11 ? (void *)history
                                   : (void *)history_p2));
  calls++;
}
static void stock_sample(void *p, uint32_t pad, const void *c, const void *m) {
  assert(p == history && c == cursor && m == input);
  assert(pad < 4);
  sample_calls++;
}
static void *get_history(void *p, int back) {
  assert(p == history && back == 0);
  return p;
}
static void setup(void) {
  memset(list, 0, sizeof(list));
  memset(input, 0, sizeof(input));
  memset(cursor, 0, sizeof(cursor));
  memset(history, 0, sizeof(history));
  memset(history_p2, 0, sizeof(history_p2));
  active = 1;
  two_player = 1;
  native_lab_installed = 1;
  native_lab_action_hooks_installed = 1;
  native_skill_feint_vptr = 0;
  calls = sample_calls = prime_calls = 0;
  check_routed_cursor = 0;
  expected_previous = 61;
  for (unsigned i = 0; i < 3; ++i)
    native_lab_optional_live_units[i].vptr = 0;
  native_pad_lab_reset();
  native_lab_list_update_original = stock_list;
  native_lab_sample_original = stock_sample;
  native_lab_history_get = get_history;
  original_input_unit = &objects[96];
  accessor = original_input_unit;
  // Independently checked by executing both native constructors and the real
  // ThinkUnitManager::Exec in test_com_defence_v130.py.
  *(void **)(input+0x08) = &accessor;
  *(void **)(input+0x18) = cursor;
  *(uint32_t *)(input+0x24) = 4;
  __atomic_store_n(&native_lab_input_units[0], (uintptr_t)history,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&native_lab_input_units[1], (uintptr_t)history_p2,
                   __ATOMIC_RELEASE);
  for (unsigned i = 0; i < sizeof(native_lab_units)/sizeof(native_lab_units[0]); i++) {
    NativeLabUnit *unit = &native_lab_units[i];
    unit->vptr = 1000+unit->kind;
    objects[unit->kind] = unit->vptr;
    *(void **)(list+0x3bf8+unit->kind*8) = &objects[unit->kind];
  }
  for (unsigned i = 0;
       i < sizeof(native_lab_optional_penalty_units) /
               sizeof(native_lab_optional_penalty_units[0]);
       ++i) {
    NativeLabUnit *unit = &native_lab_optional_penalty_units[i];
    unit->vptr = 1000 + unit->kind;
    objects[unit->kind] = unit->vptr;
    *(void **)(list + 0x3bf8 + unit->kind * 8) = &objects[unit->kind];
  }
}
static void run(const uint32_t *entries, uint32_t n) {
  unsigned char expected_cursor[sizeof(cursor)];
  memcpy(expected_cursor, cursor, sizeof(expected_cursor));
  const uint32_t player = *(const uint32_t *)(input + 0x24);
  if (active && *(void **)(input + 0x08) &&
      *(void **)(input + 0x18) && player < 22 &&
      (player < 11 || two_player)) {
    const int32_t pad = player < 11 ? 0 : 1;
    memcpy(expected_cursor + 0x10, &pad, sizeof(pad));
  }
  *(uint32_t *)list = n;
  memcpy(list+4, entries, n*4);
  memcpy(before, list, sizeof(list));
  memcpy(expected_routed_cursor, expected_cursor, sizeof(cursor));
  check_routed_cursor = 1;
  native_lab_list_update(list, input, expected_previous, 7);
  check_routed_cursor = 0;
  assert(calls == 1);
  assert(accessor == original_input_unit); // Scoped binding was restored.
  assert(!memcmp(cursor, expected_cursor, sizeof(cursor)));
}
static void unchanged(void) { assert(!memcmp(list, before, sizeof(list))); }

static void enable_live_units(void) {
  const uint32_t keys[3] = {16, 14, 11};
  for (unsigned i = 0; i < 3; ++i) {
    NativeLabUnit *u = &native_lab_optional_live_units[i];
    u->vptr = live_objects[i].vptr = 1000 + u->kind;
    live_objects[i].key = keys[i];
    *(void **)(list + 0x3bf8 + u->kind * 8) = &live_objects[i];
  }
}

static void test_live_controls(void) {
  const uint32_t attack[] = {78,79,83,96};
  const uint32_t defence[] = {85,86,87,88,89,96};
  const uint32_t expected_attack[] = {24,3,0,1,2,10,96};
  const uint32_t expected_feint[] = {24,23,3,0,1,2,10,96};
  const uint32_t expected_defence[] = {24,8,5,6,9,7,11,96};
  for (uint32_t pad = 0; pad < 2; ++pad) {
    setup(); enable_live_units();
    *(uint32_t *)(input + 0x24) = pad ? 15 : 4;
    *(int32_t *)(cursor + 16) = (int32_t)pad;
    run(attack, 4);
    assert(*(uint32_t *)list == 7);
    assert(!memcmp(list + 4, expected_attack, sizeof(expected_attack)));
    for (uint32_t kick = 1; kick <= 3; kick += 2) {
      setup(); enable_live_units(); expected_previous = kick;
      *(uint32_t *)(input + 0x24) = pad ? 15 : 4;
      *(int32_t *)(cursor + 16) = (int32_t)pad;
      run(attack, 4);
      assert(*(uint32_t *)list == 8);
      assert(!memcmp(list + 4, expected_feint, sizeof(expected_feint)));
    }
    setup(); enable_live_units();
    *(uint32_t *)(input + 0x24) = pad ? 15 : 4;
    *(int32_t *)(cursor + 16) = (int32_t)pad;
    run(defence, 6);
    assert(*(uint32_t *)list == 8);
    assert(!memcmp(list + 4, expected_defence, sizeof(expected_defence)));
  }
  // Wrong PadId or vtable disables only that optional action. Ordinary
  // passing never becomes a feint; mixed possession never rushes the keeper.
  setup(); enable_live_units(); live_objects[0].key = 12;
  run(defence, 6);
  assert(!native_lab_has_kind((uint32_t *)(list + 4), *(uint32_t *)list, 8));
  setup(); enable_live_units(); live_objects[1].vptr++;
  expected_previous = 3; run(attack, 4);
  assert(!native_lab_has_kind((uint32_t *)(list + 4), *(uint32_t *)list, 23));
  setup(); enable_live_units(); expected_previous = 0; run(attack, 4);
  assert(!native_lab_has_kind((uint32_t *)(list + 4), *(uint32_t *)list, 23));
  setup(); enable_live_units();
  const uint32_t mixed[] = {78,79,85,89}; run(mixed, 4);
  assert(!native_lab_has_kind((uint32_t *)(list + 4), *(uint32_t *)list, 8));
  setup(); enable_live_units();
  const uint32_t penalty[] = {92,85,89}; run(penalty, 3);
  assert(!native_lab_has_kind((uint32_t *)(list + 4), *(uint32_t *)list, 8));
  assert(!native_lab_has_kind((uint32_t *)(list + 4), *(uint32_t *)list, 24));
  setup(); enable_live_units();
  const uint32_t setplay[] = {90,95,78,79}; run(setplay, 4);
  assert(!native_lab_has_kind((uint32_t *)(list + 4), *(uint32_t *)list, 23));
  assert(!native_lab_has_kind((uint32_t *)(list + 4), *(uint32_t *)list, 24));
  setup(); enable_live_units(); active = 0; run(attack, 4); unchanged();
  setup(); enable_live_units(); two_player = 0;
  *(uint32_t *)(input + 0x24) = 15; run(defence, 6); unchanged();
}

static void setup_cursor_info(void) {
  memset(cursor_info, 0, sizeof(cursor_info));
  for (uint32_t i = 0; i < 24; ++i) {
    unsigned char *entry = cursor_info + i * 0xa0;
    const int32_t no_pad = -1;
    const uint32_t no_player = 0xff;
    entry[0] = 1;
    entry[1] = (uint8_t)i;
    memcpy(entry + 0x10, &no_pad, sizeof(no_pad));
    memcpy(entry + 0x20, &no_player, sizeof(no_player));
  }
  unsigned char *home = cursor_info + 3 * 0xa0;
  const int32_t home_pad = 0;
  const uint32_t home_player = 4;
  home[0] = 0;
  memcpy(home + 0x10, &home_pad, sizeof(home_pad));
  memcpy(home + 0x20, &home_player, sizeof(home_player));
  memset(home + 0x6c, 0x5a, 0x34); // Stock support settings must be cloned.
}

static void test_single_player_cursor_ownership(void) {
  // Reproduce both routes missed by the old pad-number-only correction:
  // mobile ownership with no physical pad, and a retained physical P2 cursor.
  for (unsigned scenario = 0; scenario < 3; ++scenario) {
    setup();
    setup_cursor_info();
    unsigned char *away = cursor_info + 5 * NATIVE_LAB_CURSOR_SIZE;
    const int32_t away_pad = scenario == 0 ? -1 : (int32_t)(scenario - 1);
    const uint32_t away_player = 15;
    away[0] = 2;
    away[3] = scenario == 0 ? 1 : 0;
    memcpy(away + 0x10, &away_pad, sizeof(away_pad));
    memcpy(away + 0x20, &away_player, sizeof(away_player));
    memset(away + 0x6c, 0x6b, 0x34);
    assert(native_lab_cursor_is_user(away));
    unsigned char expected[sizeof(cursor_info)];
    memcpy(expected, cursor_info, sizeof(expected));
    const int32_t no_pad = -1;
    memcpy(expected + 5 * NATIVE_LAB_CURSOR_SIZE + 0x10,
           &no_pad, sizeof(no_pad));
    expected[5 * NATIVE_LAB_CURSOR_SIZE + 0x0d] = 1;
    two_player = 0;
    pes_match_cursor_info_ready(cursor_info);
    assert(!memcmp(expected, cursor_info, sizeof(expected)));
    assert(!native_lab_cursor_is_user(away));
    assert(native_lab_cursor_player(away) == away_player);
    assert(native_lab_debug_owner_mask == 1u);
    assert(native_lab_debug_cursor_slots == 4u);
    pes_match_cursor_info_ready(cursor_info); // Repeated tmpdb finalization.
    assert(!memcmp(expected, cursor_info, sizeof(expected)));
  }

  setup();
  setup_cursor_info();
  pes_match_cursor_info_ready(cursor_info); // Accepted two-pad path.
  assert(native_lab_debug_owner_mask == 3u);
  two_player = 0;
  pes_match_cursor_info_ready(cursor_info); // Next match is versus COM.
  assert(native_lab_debug_owner_mask == 1u);
  assert(native_lab_cursor_pad(cursor_info) == -1);
  assert(cursor_info[0x0d] == 1);
  two_player = 1;
  pes_match_cursor_info_ready(cursor_info); // Two-pad ownership can return.
  assert(native_lab_debug_owner_mask == 3u);
  assert(native_lab_cursor_pad(cursor_info + NATIVE_LAB_CURSOR_SIZE) == 1);
  assert(cursor_info[NATIVE_LAB_CURSOR_SIZE + 0x0d] == 0);

  setup();
  setup_cursor_info();
  unsigned char unchanged[sizeof(cursor_info)];
  memcpy(unchanged, cursor_info, sizeof(unchanged));
  active = 0;
  pes_match_cursor_info_ready(cursor_info);
  assert(!memcmp(unchanged, cursor_info, sizeof(unchanged)));
  pes_match_cursor_info_ready(NULL);
}

static void test_single_stick_camera_routing(void) {
  const uint32_t contexts[] = {PES_SETPLAY_CORNER, PES_SETPLAY_GOAL_KICK, PES_SETPLAY_FREE_KICK};
  for (uint32_t pad=0; pad<2; ++pad) for (unsigned c=0; c<3; ++c) {
    setup();
    native_lab_debug_context=native_lab_published_setplay_context=contexts[c];
    native_lab_debug_stock_mask=0;
    native_lab_debug_setplay_pad=pad;
    const float curl=.4f, height=9;
    memcpy(&native_lab_command_curl_bits[pad], &curl, 4);
    memcpy(&native_lab_command_vertical_bits[pad], &height, 4);
    uint32_t buttons=(1u<<7)|(1u<<2); // R1 and Y: preserve kick button
    int32_t x=16000,y=-12000,rx=0,ry=0;
    pes_controller_native_pad_lab_route_camera_stick(pad,1,1,&buttons,&x,&y,&rx,&ry);
    assert(x==0 && y==0 && rx==16000 && ry==-12000);
    assert(buttons==(1u<<2) && (native_lab_single_camera_mask & (1u<<pad)));
    pes_controller_native_pad_lab_debug_input(pad,buttons,x,y,rx,ry,1);
    float stored;
    memcpy(&stored,&native_lab_command_curl_bits[pad],4); assert(stored==curl);
    memcpy(&stored,&native_lab_command_vertical_bits[pad],4); assert(stored==height);
    // Release modifier: normal LS again, no stale emulated RS.
    buttons=0; x=16000; y=-12000; rx=ry=0;
    pes_controller_native_pad_lab_route_camera_stick(pad,1,1,&buttons,&x,&y,&rx,&ry);
    assert(x==16000 && y==-12000 && rx==0 && ry==0);
    assert(!(native_lab_single_camera_mask & (1u<<pad)));
    // Full controller, non-owner, disconnected, and taker chord stay untouched.
    for (unsigned mode=0;mode<4;mode++) {
      buttons=(1u<<7) | (mode==3 ? 1u<<4 : 0);
      const uint32_t before_buttons=buttons;
      x=16000; y=-12000; rx=2345; ry=1234;
      const uint32_t target=mode==1 ? 1-pad : pad;
      pes_controller_native_pad_lab_route_camera_stick(target,mode!=0,mode!=2,
          &buttons,&x,&y,&rx,&ry);
      assert(x==16000 && y==-12000 && rx==2345 && ry==1234);
      assert(buttons==before_buttons && !(native_lab_single_camera_mask & (1u<<target)));
    }
  }
  // No camera override for throw-ins, ordinary play, or far-free-kick tactics.
  for (unsigned mode=0;mode<3;mode++) {
    native_lab_debug_context=mode==0 ? PES_SETPLAY_NONE : mode==1 ? PES_SETPLAY_THROW_IN : PES_SETPLAY_FREE_KICK;
    native_lab_debug_stock_mask=mode==2 ? PES_NATIVE_LAB_STOCK_FREEKICK_TACTICS : 0;
    native_lab_debug_setplay_pad=0;
    uint32_t buttons=1u<<7; int32_t x=16000,y=0,rx=0,ry=0;
    pes_controller_native_pad_lab_route_camera_stick(0,1,1,&buttons,&x,&y,&rx,&ry);
    assert(x==16000 && rx==0 && buttons==(1u<<7));
  }
  native_pad_lab_reset();
  assert(native_lab_single_camera_mask==0);
}

static void test_directional_skill_scheduling(void) {
  const uint32_t attack[] = {78,79,83};
  const uint32_t expected[] = {3,0,1,2,25,10};
  const uint32_t defence[] = {85,86,83};
  const uint32_t corner[] = {65,90,78,83};
  const uint32_t cinematic[] = {28,29,94,95};
  uint32_t commands[2] = {1,1};
  for (unsigned pad=0; pad<2; ++pad) {
    for (unsigned scenario=0; scenario<9; ++scenario) {
      setup();
      *(uint32_t *)(input+0x24) = pad ? 15u : 4u;
      *(void **)(input+0x10) = commands;
      native_skill_feint_vptr = 0x12345000u;
      void *unit = list+NATIVE_SKILL_FEINT_OBJECT;
      *(uintptr_t *)unit = native_skill_feint_vptr;
      *(uint32_t *)((char *)unit+8) = NATIVE_SKILL_FEINT_PAD_ID;
      *(void **)(list+NATIVE_SKILL_LIST_OBJECTS+NATIVE_SKILL_KIND_FEINT*8) = unit;
      // Another pad holding a face button must not block this pad's skill.
      if (pad) native_lab_debug_buttons = 15u;
      else native_lab_debug_buttons_p2 = 15u;
      if (scenario==1) {
        if (pad) native_lab_debug_buttons_p2 = 1u;
        else native_lab_debug_buttons = 1u;
      }
      if (scenario==2) expected_previous = 3u;
      if (scenario==5) active = 0;
      if (scenario==7) *(uintptr_t *)unit ^= 16u;
      if (scenario==8) *(void **)(input+0x10) = NULL;
      if (scenario==3) run(defence,3);
      else if (scenario==4) run(corner,4);
      else if (scenario==6) run(cinematic,4);
      else run(attack,3);
      if (scenario==0) {
        assert(*(uint32_t *)list==6u);
        assert(!memcmp(list+4,expected,sizeof(expected)));
      } else {
        assert(!native_lab_has_kind((uint32_t *)(list+4),*(uint32_t *)list,25));
      }
    }
  }
  // An AWAY CPU cannot enter the human skill scheduler in one-player play.
  setup(); two_player=0;
  *(uint32_t *)(input+0x24)=15u;
  run(attack,3);
  unchanged();
}

int main(void) {
  test_directional_skill_scheduling();
  test_live_controls();
  test_single_stick_camera_routing();
  test_single_player_cursor_ownership();
  setup();
  setup_cursor_info();
  pes_match_cursor_info_ready(cursor_info);
  PesNativePadLabDebug debug;
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.owner_mask == 3u);
  assert((debug.cursor_slots & 0xffu) == 4u); // HOME CursorNo 3, encoded +1.
  assert(((debug.cursor_slots >> 8) & 0xffu) == 1u); // First empty slot.
  assert(debug.cursor_slots & (1u << 16));
  unsigned char *away_cursor = cursor_info;
  assert(away_cursor[0] == 2 && away_cursor[1] == 0 &&
         away_cursor[6] == 0 && away_cursor[0x0d] == 0);
  assert(native_lab_cursor_pad(away_cursor) == 1);
  assert(native_lab_cursor_player(away_cursor) == 15);
  assert(!memcmp(away_cursor + 0x6c, cursor_info + 3 * 0xa0 + 0x6c, 0x34));
  const uint32_t first_slots = debug.cursor_slots;
  pes_match_cursor_info_ready(cursor_info); // Idempotent: keep stock AWAY.
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.owner_mask == 3u && debug.cursor_slots == (first_slots & 0xffffu));

  const uint32_t attack[] = {94,78,79,80,83,57};
  const uint32_t expected[] = {94,3,0,1,2,10,57};
  setup(); run(attack,6);
  assert(*(uint32_t *)list == 7);
  assert(!memcmp(list+4, expected, sizeof(expected)));
  assert(!memcmp(list+0x188, before+0x188, sizeof(list)-0x188));
  assert((pes_controller_native_pad_lab_status() & 12) == 12);

  const uint32_t defence[] = {84,85,86,87,88,89};
  const uint32_t expected_defence[] = {12,5,6,9,7,11};
  setup(); run(defence,6);
  assert(*(uint32_t *)list == 6);
  assert(!memcmp(list+4, expected_defence, sizeof(expected_defence)));

  // Mobile penalty remains for lifecycle/Update2D, while the native console
  // guide/action are appended. Execution reads this pad's real PadAccessor.
  const uint32_t penalty[] = {91};
  const uint32_t expected_penalty[] = {91,27,37};
  setup(); run(penalty,1);
  assert(*(uint32_t *)list == 3);
  assert(!memcmp(list+4, expected_penalty, sizeof(expected_penalty)));
  assert(native_lab_penalty_action_units[0] == (uintptr_t)&objects[37]);
  assert(pes_controller_native_penalty_ready(0, PES_PENALTY_KICKER));

  // Keeper uses the three native console layers; no mobile ScreenTap is
  // needed, and an ambiguous list can safely carry both role suites.
  const uint32_t penalty_keeper[] = {92,93};
  const uint32_t expected_penalty_keeper[] = {92,93,43,44,66};
  setup(); run(penalty_keeper,2);
  assert(*(uint32_t *)list == 5);
  assert(!memcmp(list+4, expected_penalty_keeper,
                 sizeof(expected_penalty_keeper)));
  const uint32_t penalty_both[] = {91,92,93};
  const uint32_t expected_penalty_both[] = {91,92,93,27,37,43,44,66};
  setup(); run(penalty_both,3);
  assert(*(uint32_t *)list == 8);
  assert(!memcmp(list+4, expected_penalty_both,
                 sizeof(expected_penalty_both)));

  // Optional penalty ABI failure is local and non-fatal. It must neither
  // rewrite the penalty list nor raise global ABI ERROR for normal gameplay.
  setup();
  objects[NATIVE_LAB_KIND_PENALTY_KICK] = 0;
  run(penalty, 1);
  assert(*(uint32_t *)list == 1 && ((uint32_t *)list)[1] == 91);
  assert(!(pes_controller_native_pad_lab_status() & 128u));
  assert(!pes_controller_native_penalty_ready(0, PES_PENALTY_KICKER));

  // MobileSetplayKick must run before SetplayGuide so its Pull/Release command
  // cannot be masked by a non-zero LS guide command. The real guide still runs
  // on idle frames and RS retains the stable V7 camera angle.
  const uint32_t goal_kick[] = {61,60,95,64,90,96};
  setup(); run(goal_kick,6);
  const uint32_t expected_goal_kick[] = {61,60,95,64,90,26,96};
  assert(*(uint32_t *)list == 7);
  assert(!memcmp(list+4, expected_goal_kick, sizeof(expected_goal_kick)));
  assert(native_lab_action_units[0][NATIVE_LAB_ACTION_SHORT] ==
         (uintptr_t)&objects[0]);
  assert(native_lab_action_units[0][NATIVE_LAB_ACTION_LONG] ==
         (uintptr_t)&objects[1]);
  assert(native_lab_action_units[0][NATIVE_LAB_ACTION_SHOOT] ==
         (uintptr_t)&objects[3]);
  assert(native_lab_action_units[0][NATIVE_LAB_ACTION_GUIDE] ==
         (uintptr_t)&objects[26]);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.context == PES_SETPLAY_GOAL_KICK);
  assert(debug.stock_mask == (PES_NATIVE_LAB_STOCK_MOBILE_KICK |
                              PES_NATIVE_LAB_STOCK_MOBILE_CAMERA |
                              PES_NATIVE_LAB_STOCK_GOALKICK_SUPPORT));
  assert(debug.route_mask == (PES_NATIVE_LAB_ROUTE_MOBILE_KICK_BRIDGE |
                              PES_NATIVE_LAB_ROUTE_SHORT_PASS |
                              PES_NATIVE_LAB_ROUTE_LONG_PASS |
                              PES_NATIVE_LAB_ROUTE_SHOOT |
                              PES_NATIVE_LAB_ROUTE_GOALKICK_SUPPORT |
                              PES_NATIVE_LAB_ROUTE_CAMERA_STICK |
                              PES_NATIVE_LAB_ROUTE_SETPLAY_GUIDE));
  assert(debug.trajectory_enabled == 0); // Goal kicks use the accepted no-arc preset.
  assert((debug.status & (32u|64u)) == (32u|64u));
  pes_controller_native_pad_lab_debug_input(0, 0x15u, -1234, 2345,
                                             3456, -4567, 1);
  pes_controller_native_pad_lab_debug_input(1, 0x2au, 111, -222,
                                             -333, 444, 1);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.buttons == 0x15u && debug.axis_x == -1234 &&
         debug.axis_y == 2345 && debug.right_axis_x == 3456 &&
         debug.right_axis_y == -4567 && debug.connected == 1);
  assert(debug.connected_mask == 3u && debug.buttons_p2 == 0x2au &&
         debug.axis_x_p2 == 111 && debug.axis_y_p2 == -222 &&
         debug.right_axis_x_p2 == -333 && debug.right_axis_y_p2 == 444);

  const uint32_t corner[] = {61,60,95,65,70,90,96};
  setup(); run(corner,7);
  const uint32_t expected_corner[] = {61,60,95,65,70,90,26,96};
  assert(*(uint32_t *)list == 8);
  assert(!memcmp(list+4, expected_corner, sizeof(expected_corner)));
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.trajectory_enabled == 1);
  assert(debug.context == PES_SETPLAY_CORNER);
  assert(debug.stock_mask == (PES_NATIVE_LAB_STOCK_MOBILE_KICK |
                              PES_NATIVE_LAB_STOCK_MOBILE_CAMERA |
                              PES_NATIVE_LAB_STOCK_SHORT_CORNER |
                              PES_NATIVE_LAB_STOCK_CORNER_TACTICS));
  assert(debug.route_mask == (PES_NATIVE_LAB_ROUTE_MOBILE_KICK_BRIDGE |
                              PES_NATIVE_LAB_ROUTE_SHORT_PASS |
                              PES_NATIVE_LAB_ROUTE_LONG_PASS |
                              PES_NATIVE_LAB_ROUTE_SHOOT |
                              PES_NATIVE_LAB_ROUTE_CAMERA_STICK |
                              PES_NATIVE_LAB_ROUTE_CORNER_TACTICS |
                              PES_NATIVE_LAB_ROUTE_SETPLAY_GUIDE));

  // The other local player's ordinary defensive list must not tear down the
  // corner owner. This used to clear the native helper every frame and the
  // following attacking update then cleared the frozen/charging gauge.
  native_lab_gauge_active_mask = 1u;
  native_lab_gauge_charging_mask = 0u;
  native_lab_gauge_power_milli_by_pad[0] = 800u;
  native_lab_gauge_linger_frames_by_pad[0] = 180u;
  *(uint32_t *)(input + 0x24) = 15;
  *(int32_t *)(cursor + 16) = 1;
  calls = 0;
  run(defence, 6);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.context == PES_SETPLAY_CORNER);
  assert(debug.setplay_pad == 0u);
  assert(debug.gauge_active_mask & 1u);
  *(uint32_t *)(input + 0x24) = 4;
  *(int32_t *)(cursor + 16) = 0;
  calls = 0;
  run(corner, 7);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.context == PES_SETPLAY_CORNER);
  assert(debug.gauge_active_mask & 1u);

  pes_controller_native_pad_lab_debug_input(0, 1u << 7, 0, 0, 0, 0, 1);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.trajectory_enabled == 1); // R can no longer disable the trail.
  pes_controller_native_pad_lab_debug_input(0, 0, 0, 0, 0, 0, 1);
  pes_controller_native_pad_lab_debug_input(0, 1u << 7, 0, 0, 0, 0, 1);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.trajectory_enabled == 1);

  // The set-play owner's own ordinary list remains authoritative at action
  // end, so the helper cannot leak into open play.
  *(uint32_t *)(input + 0x24) = 4;
  *(int32_t *)(cursor + 16) = 0;
  calls = 0;
  run(defence, 6);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.context == PES_SETPLAY_NONE);

  const uint32_t free_kick[] = {61,60,95,72,75,90,96};
  setup(); run(free_kick,7);
  const uint32_t expected_free_kick[] = {61,60,95,72,75,90,26,96};
  assert(*(uint32_t *)list == 8);
  assert(!memcmp(list+4, expected_free_kick, sizeof(expected_free_kick)));
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.context == PES_SETPLAY_FREE_KICK);
  assert(debug.stock_mask == (PES_NATIVE_LAB_STOCK_MOBILE_KICK |
                              PES_NATIVE_LAB_STOCK_MOBILE_CAMERA |
                              PES_NATIVE_LAB_STOCK_FREEKICK_TACTICS |
                              PES_NATIVE_LAB_STOCK_FREEKICK_POSITION));
  assert(debug.route_mask == (PES_NATIVE_LAB_ROUTE_MOBILE_KICK_BRIDGE |
                              PES_NATIVE_LAB_ROUTE_SHORT_PASS |
                              PES_NATIVE_LAB_ROUTE_LONG_PASS |
                              PES_NATIVE_LAB_ROUTE_SHOOT |
                              PES_NATIVE_LAB_ROUTE_CAMERA_STICK |
                              PES_NATIVE_LAB_ROUTE_FREEKICK_TACTICS |
                              PES_NATIVE_LAB_ROUTE_SETPLAY_GUIDE));
  pes_controller_native_pad_lab_publish_setplay_context(
      PES_SETPLAY_FREE_KICK);
  pes_controller_native_pad_lab_debug_input(1, 1u << 7, 0, 0, 0, 0, 1);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  // Far free kicks intentionally expose no trajectory preview at all.
  assert(debug.trajectory_enabled == 0);

  // The close-range free-kick variant omits the tactics/position units. Its
  // semantic ButtonSetplay context is a guarded fallback only while kind 90
  // (MobileSetplayKick) is actually in the stock list.
  const uint32_t close_free_kick[] = {61,60,95,90,96};
  setup();
  pes_controller_native_pad_lab_publish_setplay_context(
      PES_SETPLAY_FREE_KICK);
  run(close_free_kick,5);
  const uint32_t expected_close_free_kick[] = {61,60,95,90,26,96};
  assert(*(uint32_t *)list == 6);
  assert(!memcmp(list+4, expected_close_free_kick,
                 sizeof(expected_close_free_kick)));
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.context == PES_SETPLAY_FREE_KICK);
  assert(debug.stock_mask == (PES_NATIVE_LAB_STOCK_MOBILE_KICK |
                              PES_NATIVE_LAB_STOCK_MOBILE_CAMERA));

  // MobileSetplayKick +0x38 contains our previous frame after write-back.
  // Holding a small LS-X offset must therefore reuse the separately captured
  // stock baseline instead of accumulating the offset and spinning each tick.
  const float stock_angle = 90.0f;
  int same_target = 0;
  const float first_base = native_lab_stable_setplay_base_angle(
      0, 4, stock_angle, &same_target);
  assert(!same_target && fabsf(first_base - stock_angle) < 0.0001f);
  native_lab_command_angle_valid_mask = 1u;
  const float overwritten_previous_frame = 12.5f;
  const float second_base = native_lab_stable_setplay_base_angle(
      0, 4, overwritten_previous_frame, &same_target);
  assert(same_target && fabsf(second_base - stock_angle) < 0.0001f);
  const float small_left_x = native_lab_normalize_axis(8192);
  const float first_angle = first_base - small_left_x * 60.0f;
  const float second_angle = second_base - small_left_x * 60.0f;
  assert(fabsf(first_angle - second_angle) < 0.0001f);

  // Variants that already contain a guide are normalized as well. A guide
  // before kind 90 could otherwise consume LS and mask the kick release.
  const uint32_t existing_guide[] = {61,60,95,26,90,96};
  setup();
  pes_controller_native_pad_lab_publish_setplay_context(
      PES_SETPLAY_FREE_KICK);
  run(existing_guide,6);
  assert(*(uint32_t *)list == 6);
  assert(!memcmp(list+4, expected_close_free_kick,
                 sizeof(expected_close_free_kick)));

  // Throw-ins use their dedicated body-angle unit. The reduced list can omit
  // MobileSetplayKick entirely and must still retain the semantic context.
  const uint32_t throw_in[] = {61,60,62,96};
  setup();
  pes_controller_native_pad_lab_publish_setplay_context(PES_SETPLAY_THROW_IN);
  run(throw_in,4);
  unchanged();
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.context == PES_SETPLAY_THROW_IN);
  assert(debug.route_mask & PES_NATIVE_LAB_ROUTE_THROWIN_AIM);

  const uint32_t throw_with_kick[] = {61,60,62,90,96};
  const uint32_t expected_throw_with_kick[] = {61,60,90,62,96};
  setup();
  pes_controller_native_pad_lab_publish_setplay_context(PES_SETPLAY_THROW_IN);
  run(throw_with_kick,5);
  assert(*(uint32_t *)list == 5);
  assert(!memcmp(list+4, expected_throw_with_kick,
                 sizeof(expected_throw_with_kick)));

  const uint32_t no_mobile_kick[] = {61,60,95,96};
  setup();
  pes_controller_native_pad_lab_publish_setplay_context(
      PES_SETPLAY_FREE_KICK);
  run(no_mobile_kick,4);
  unchanged();
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.context == PES_SETPLAY_NONE);

  setup(); active = 0; run(attack,6); unchanged(); // Exhibition.
  assert(pes_controller_native_pad_lab_status() == 0);
  setup(); two_player = 0; *(uint32_t *)(input+0x24) = 11;
  run(attack,6); unchanged(); // Away stays CPU outside the 2P lab.
  setup(); *(uint32_t *)(input+0x24) = 11; *(int32_t *)(cursor+16) = -1;
  run(attack,6); // Away is rewritten through native pad one in 2P lab.
  assert(*(uint32_t *)list == 7);
  assert(!memcmp(list+4, expected, sizeof(expected)));
  assert(*(int32_t *)(cursor+16) == 1);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert((debug.accessor_bind_mask & 2u) &&
         (debug.route_player_mask & 2u));
  setup(); *(int32_t *)(cursor+16) = -1; run(attack,6);
  assert(*(int32_t *)(cursor+16) == 0); // Home ownership is repaired to P1.
  setup(); *(void **)(input+0x08) = NULL; run(attack,6); unchanged();
  setup(); objects[10] = 123; run(attack,6); unchanged(); // Unexpected ABI.
  assert(pes_controller_native_pad_lab_status() & 128);

  // Keep context scheduling; an idle/cinematic list must not gain move/shoot.
  const uint32_t cinematic[] = {28,29,94,95};
  setup(); run(cinematic,4); unchanged();
  const uint32_t duplicate[] = {0,78,79};
  setup(); run(duplicate,3);
  assert(*(uint32_t *)list == 4); // Short pass selected only once.
  const uint32_t invalid[] = {78,999};
  setup(); run(invalid,2); unchanged(); // No partial write.
  setup(); *(uint32_t *)list = 98; memcpy(before,list,sizeof(list));
  native_lab_list_update(list,input,61,7); unchanged();

  // Native sampler is forwarded, observed, NEVER fabricated or patched.
  setup(); history[0] = 1u << 14;
  uint32_t copy[5]; memcpy(copy,history,sizeof(copy));
  native_lab_sample(history,0,cursor,input);
  assert(sample_calls == 1 && (pes_controller_native_pad_lab_status() & 2));
  assert(prime_calls == 1);
  assert(!memcmp(history,copy,sizeof(copy)));
  native_pad_lab_reset();
  native_lab_sample(history,1,cursor,input);
  assert(pes_controller_native_pad_lab_status() & 2);
  assert(prime_calls == 2);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.native_sample_mask == 2u && debug.prime_mask == 2u &&
         debug.native_keys_p2 == (1u << 14));
  const uint32_t latched_status = native_lab_status;
  active = 0; native_lab_sample(history,0,cursor,input);
  assert(native_lab_status == latched_status && sample_calls == 3);
  setup();
  float power = .75f, right_power = .625f;
  memcpy(history+2,&power,4);
  memcpy(history+4,&right_power,4);
  native_lab_sample(history,0,cursor,input);
  assert(pes_controller_native_pad_lab_status() & 2);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert(debug.native_power_milli == 750);
  assert(debug.native_right_power_milli == 625);
  assert(debug.gauge_owner_pad == 0);
  assert(debug.gauge_power_milli == 0);

  // A normal-gameplay native press has no set-play active_action token. Its
  // independent charging bit must keep the per-pad gauge alive until release,
  // then the pad-local linger owns the final value.
  native_pad_lab_reset();
  active = 1;
  native_lab_gauge_active_mask = 1u;
  native_lab_gauge_charging_mask = 1u;
  native_lab_gauge_power_milli_by_pad[0] = 625u;
  native_lab_gauge_anchor_x_milli[0] = 640000;
  native_lab_gauge_anchor_y_milli[0] = 400000;
  native_lab_gauge_anchor_ttl[0] = 12u;
  pes_controller_native_pad_lab_debug_input(0, 0, 0, 0, 0, 0, 1);
  pes_controller_native_pad_lab_debug_snapshot(&debug);
  assert((debug.gauge_active_mask & 1u) &&
         (debug.gauge_anchor_valid_mask & 1u) &&
         debug.gauge_power_milli == 625u &&
         debug.gauge_anchor_x_milli == 640000);
  native_lab_gauge_charging_mask = 0;
  native_lab_gauge_linger_frames_by_pad[0] = 2u;
  pes_controller_native_pad_lab_debug_input(0, 0, 0, 0, 0, 0, 1);
  pes_controller_native_pad_lab_debug_input(0, 0, 0, 0, 0, 0, 1);
  assert(native_lab_gauge_active_mask & 1u);
  pes_controller_native_pad_lab_debug_input(0, 0, 0, 0, 0, 0, 1);
  assert(!(native_lab_gauge_active_mask & 1u));

  // Set-play releases use a longer cancellation guard so a far free-kick
  // taker's run-up cannot expire the bar before contact. Ordinary gameplay
  // keeps the shorter baseline guard.
  native_pad_lab_reset();
  native_lab_debug_context = PES_SETPLAY_FREE_KICK;
  assert(native_lab_gauge_release_linger() == 900u);
  native_pad_lab_reset();
  assert(native_lab_gauge_release_linger() == 180u);

  // Release freezes the gauge. Ball movement during a wind-up is not enough:
  // the ball must also separate from the nearest observed foot position for
  // three consecutive samples before the completed action removes the bar.
  native_lab_gauge_active_mask = 1u;
  native_lab_gauge_charging_mask = 0u;
  native_lab_gauge_power_milli_by_pad[0] = 800u;
  native_lab_gauge_linger_frames_by_pad[0] = 180u;
  native_lab_gauge_observe_released_ball(0, 10.0f, 0.0f, 20.0f,
                                         9.5f, 0.0f, 20.0f);
  assert(native_lab_gauge_active_mask & 1u);
  native_lab_gauge_observe_released_ball(0, 10.1f, 0.0f, 20.1f,
                                         9.6f, 0.0f, 20.1f);
  assert(native_lab_gauge_active_mask & 1u);
  native_lab_gauge_observe_released_ball(0, 10.4f, 0.0f, 20.0f,
                                         9.9f, 0.0f, 20.0f);
  assert(native_lab_gauge_active_mask & 1u);
  native_lab_gauge_observe_released_ball(0, 11.2f, 0.0f, 20.0f,
                                         10.0f, 0.0f, 20.0f);
  assert(native_lab_gauge_active_mask & 1u);
  native_lab_gauge_observe_released_ball(0, 11.3f, 0.0f, 20.0f,
                                         10.0f, 0.0f, 20.0f);
  assert(native_lab_gauge_active_mask & 1u);
  native_lab_gauge_observe_released_ball(0, 11.4f, 0.0f, 20.0f,
                                         10.0f, 0.0f, 20.0f);
  assert(!(native_lab_gauge_active_mask & 1u));
  puts("native-pad routing: pass (scope, types, actions, history, reset, bounds)");
  // Cancelled charge: native Release is never called after losing the ball.
  native_pad_lab_reset();
  native_lab_gauge_active_mask = 3u;
  native_lab_gauge_charging_mask = 3u;
  for (int i = 0; i < 3; i++) {
    pes_controller_native_pad_lab_debug_input(0, 0, 0, 0, 0, 0, 1);
    assert(native_lab_gauge_active_mask & 1u);
  }
  pes_controller_native_pad_lab_debug_input(0, 0, 0, 0, 0, 0, 1);
  assert(!(native_lab_gauge_active_mask & 1u));
  assert(native_lab_gauge_active_mask & 2u);
  for (int i = 0; i < 10; i++)
    pes_controller_native_pad_lab_debug_input(1, 1u, 0, 0, 0, 0, 1);
  assert(native_lab_gauge_active_mask & 2u);
  return 0;
}
