/* Admit the game's existing directional-skill unit before native Dribble.
 * A scoped native command-table copy also allows continuous LS steering with
 * a fresh RS flick. Native history, assist and player eligibility stay intact. */
#define NATIVE_SKILL_KIND_FEINT 25u
#define NATIVE_SKILL_LIST_OBJECTS 0x3bf8u
#define NATIVE_SKILL_FEINT_OBJECT 0x770u
/* Feint has no single trigger button: 36 is the native no-PadId sentinel. */
#define NATIVE_SKILL_FEINT_PAD_ID 36u

static uintptr_t native_skill_feint_vptr;
static uint32_t (*native_skill_feint_original)(void *, const void *, uint32_t);

#define NATIVE_SKILL_INPUT_SIZE 0x68u
#define NATIVE_SKILL_COMMAND_SIZE 0x124u
#define NATIVE_SKILL_COMMAND_LIMIT 100u
typedef struct {
  const void *history;
  const void *armed_input;
  const void *armed_unit;
  uint64_t sequence, armed_sequence, consumed_sequence;
  uint32_t player;
  int fresh_right, busy;
  /* Native fixed vector: count followed by at most 100 inline commands.
   * No frame-time allocation; a busy pad falls back to the original call. */
  uint64_t commands[(4u + NATIVE_SKILL_COMMAND_LIMIT *
                     NATIVE_SKILL_COMMAND_SIZE + 7u) / 8u];
} NativeSkillPad;
static NativeSkillPad native_skill_pads[2];

static void native_skill_controls_reset(void) {
  for (unsigned pad=0; pad<2; ++pad) {
    NativeSkillPad *state = &native_skill_pads[pad];
    state->history = state->armed_input = state->armed_unit = NULL;
    state->sequence = state->armed_sequence = state->consumed_sequence = 0;
    state->fresh_right = state->busy = 0;
  }
}

/* Called immediately after the genuine PadInputUnit::Update for a local pad.
 * Observe its real two newest samples; never manufacture a stick transition. */
static void native_skill_controls_sampled(uint32_t pad, const void *history) {
  if (pad > 1u) return;
  NativeSkillPad *state = &native_skill_pads[pad];
  state->armed_input = state->armed_unit = NULL;
  state->history = history;
  state->fresh_right = 0;
  if (++state->sequence == 0) {
    state->sequence = 1;
    state->consumed_sequence = 0;
  }
  if (!history) return;
  uint32_t head;
  memcpy(&head, (const uint8_t *)history + 0x7d0u, sizeof(head));
  if (head >= 100u) return;
  float left, right, previous_right;
  memcpy(&left, (const uint8_t *)history + head*20u + 8u, sizeof(left));
  memcpy(&right, (const uint8_t *)history + head*20u + 16u, sizeof(right));
  memcpy(&previous_right, (const uint8_t *)history +
      ((head+99u)%100u)*20u + 16u, sizeof(previous_right));
  /* Match the native command builder's 0.8 stick threshold. Arming at 0.7
   * would consume a gradual flick before native recognition can accept it. */
  state->fresh_right = left > 0.8f && left <= 1.01f &&
      right > 0.8f && right <= 1.01f && previous_right >= 0.0f &&
      previous_right <= 0.8f;
}

/* Only the four native semi-auto directional entries have this signature.
 * Change LS CLICK to native PRESS_INTERVAL; all angles, windows, ordering,
 * output kinds, RS CLICK and ZR-neutral requirements remain original. */
static uint32_t native_skill_copy_commands(void *destination,
                                           const void *source) {
  uint32_t count;
  if (!source || !destination) return 0;
  memcpy(&count, source, sizeof(count));
  if (!count || count > NATIVE_SKILL_COMMAND_LIMIT) return 0;
  memcpy(destination, source, 4u + count*NATIVE_SKILL_COMMAND_SIZE);
  uint32_t changed = 0;
  for (uint32_t index=0; index<count; ++index) {
    uint8_t *entry = (uint8_t *)destination + 4u +
                     index*NATIVE_SKILL_COMMAND_SIZE;
    uint32_t kind, steps, right_axis, left_axis, neutral;
    memcpy(&kind, entry, sizeof(kind));
    memcpy(&steps, entry+8u, sizeof(steps));
    if (kind < 2u || kind > 5u || steps != 3u) continue;
    uint8_t *rs = entry+12u, *ls = rs+28u, *zr = ls+28u;
    memcpy(&right_axis, rs, sizeof(right_axis));
    memcpy(&left_axis, ls, sizeof(left_axis));
    memcpy(&neutral, zr, sizeof(neutral));
    if (right_axis != 1u || left_axis != 0u || neutral != (1u<<9) ||
        rs[4] != 1u || rs[8] != 1u || ls[4] != 1u || ls[8] != 1u ||
        zr[4] != 8u || zr[8] != 0u) continue;
    ls[4] = 3u;
    ++changed;
  }
  return changed;
}

static uint32_t native_skill_feint_main(void *unit, const void *input,
                                        uint32_t previous) {
  if (!native_skill_feint_original) return 0;
  for (unsigned pad=0; input && pad<2; ++pad) {
    NativeSkillPad *state = &native_skill_pads[pad];
    if (state->armed_unit != unit || state->armed_input != input ||
        !state->fresh_right || !state->history || state->busy ||
        state->armed_sequence != state->sequence ||
        state->consumed_sequence == state->sequence || previous <= 3u)
      continue;
    uint32_t player;
    memcpy(&player, (const uint8_t *)input+0x24u, sizeof(player));
    if (player != state->player) continue;
    const uint8_t *cursor;
    int32_t owner;
    memcpy(&cursor, (const uint8_t *)input+0x18u, sizeof(cursor));
    if (!cursor || cursor[0x0du]) continue;
    memcpy(&owner, cursor+0x10u, sizeof(owner));
    if (owner != (int32_t)pad) continue;
    const void *table;
    memcpy(&table, (const uint8_t *)input+0x10u, sizeof(table));
    state->busy = 1;
    state->consumed_sequence = state->sequence;
    if (!native_skill_copy_commands(state->commands, table)) {
      state->busy = 0;
      break;
    }
    /* Main's guarded PadAccessor consumers read its sole history pointer.
     * Own both temporary objects for this synchronous call, so P2 never uses
     * P1's history and no shared accessor or input object is overwritten. */
    const void *local_accessor = state->history;
    const void *accessor = &local_accessor;
    const void *commands = state->commands;
    uint64_t local_input[NATIVE_SKILL_INPUT_SIZE/8u];
    memcpy(local_input, input, NATIVE_SKILL_INPUT_SIZE);
    memcpy((uint8_t *)local_input+8u, &accessor, sizeof(accessor));
    memcpy((uint8_t *)local_input+0x10u, &commands, sizeof(commands));
    const uint32_t result = native_skill_feint_original(unit, local_input, previous);
    state->busy = 0;
    return result;
  }
  return native_skill_feint_original(unit, input, previous);
}

static uint32_t native_skill_controls_candidate(
    const void *list, const void *input, uint32_t previous,
    uint32_t cobra_buttons, int live_attack, int live_defence, int live_play) {
  NativeSkillPad *state = NULL;
  uint32_t player = 22u;
  if (input) {
    memcpy(&player, (const uint8_t *)input+0x24u, sizeof(player));
    if (player < 22u) {
      state = &native_skill_pads[player < 11u ? 0u : 1u];
      state->armed_input = state->armed_unit = NULL;
    }
  }
  if (!native_skill_feint_vptr || !list || !input || !live_play ||
      !live_attack || live_defence || previous <= 3u ||
      (cobra_buttons & 0x0fu)) return 0;

  /* Keep native per-list object ownership, rather than borrowing an object
   * from another pad or constructing a guessed ThinkUnit layout. */
  const uint8_t *bytes = list;
  const void *unit;
  memcpy(&unit, bytes + NATIVE_SKILL_LIST_OBJECTS +
                    NATIVE_SKILL_KIND_FEINT * sizeof(uintptr_t), sizeof(unit));
  if (unit != bytes + NATIVE_SKILL_FEINT_OBJECT) return 0;
  uintptr_t vptr;
  uint32_t pad_id;
  memcpy(&vptr, unit, sizeof(vptr));
  memcpy(&pad_id, (const uint8_t *)unit + 8u, sizeof(pad_id));
  if (vptr != native_skill_feint_vptr || pad_id != NATIVE_SKILL_FEINT_PAD_ID)
    return 0;

  /* Main reads the actual FeintCommand vector at ThinkUnitInputData +0x10.
   * An absent/empty command table stays on the current movement route. The
   * native code owns all timing, AutoSpecialTechniques and eligibility checks. */
  const void *commands;
  uint32_t command_count;
  memcpy(&commands, (const uint8_t *)input + 0x10u, sizeof(commands));
  if (!commands) return 0;
  memcpy(&command_count, commands, sizeof(command_count));
  if (!command_count || command_count > 100u) return 0;
  const uint8_t *cursor;
  memcpy(&cursor, (const uint8_t *)input+0x18u, sizeof(cursor));
  if (state && cursor && !cursor[0x0du]) {
    int32_t pad;
    memcpy(&pad, cursor+0x10u, sizeof(pad));
    if (pad == (player < 11u ? 0 : 1)) {
      state->armed_input = input;
      state->armed_unit = unit;
      state->player = player;
      state->armed_sequence = state->sequence;
    }
  }
  return NATIVE_SKILL_KIND_FEINT;
}

#ifndef NATIVE_SKILL_CONTROLS_HOST_TEST
static int native_skill_guard_bytes(so_module *module, uintptr_t offset,
                                    uint32_t size, uint32_t expected) {
  if (offset > module->load_size || size > module->load_size - offset) return 0;
  const uint8_t *bytes = (const uint8_t *)module->load_base + offset;
  uint32_t hash = 2166136261u;
  for (uint32_t i=0; i<size; ++i) hash = (hash ^ bytes[i]) * 16777619u;
  return hash == expected;
}

static int native_skill_guard_symbol(so_module *module, const char *name,
                                     uint32_t size, uint32_t expected) {
  const uintptr_t base = (uintptr_t)module->load_virtbase;
  const uintptr_t address = so_try_find_addr_rx(module, name);
  return address && address >= base &&
      native_skill_guard_bytes(module, address - base, size, expected);
}

static int native_skill_controls_install(so_module *module) {
  native_skill_feint_vptr = 0;
  if (!module || !module->load_base || !module->load_virtbase) return 0;
  const uintptr_t vt = so_try_find_addr_rx(module,
      "_ZTVN5match3pad14ThinkUnitFeintE");
  const uintptr_t base = (uintptr_t)module->load_virtbase;
  if (!vt || vt < base || vt - base > module->load_size ||
      168u > module->load_size - (vt - base) ||
      !native_skill_guard_symbol(module,
          "_ZN5match3pad13ThinkUnitListC2Ev", 1084u, 0x1fa002cbu) ||
      !native_skill_guard_symbol(module,
          "_ZN5match3pad17ThinkUnitListWorkC2Ev", 6840u, 0xa57f8beau) ||
      !native_skill_guard_symbol(module,
          "_ZN5match3pad14ThinkUnitFeint4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE",
          1364u, 0x11c401c5u) ||
      !native_skill_guard_symbol(module,
          "_ZNK5match8registry11PadAccessor16IsCommandEnteredEPKNS0_12FeintCommandERfbfifNS_14AnimeFeintKindE",
          3752u, 0x110ce3bau) ||
      !native_skill_guard_symbol(module,
          "_ZN5match3pad18ThinkUnitInputDataC2ERKNS_22CommandPlayerInputDataE",
          180u, 0x38af9897u) ||
      !native_skill_guard_symbol(module,
          "_ZNK5match8registry11PadAccessor7IsPressENS_5PadIdEi",
          64u, 0xe7f3ea89u) ||
      !native_skill_guard_symbol(module,
          "_ZNK5match8registry12PadInputUnit3GetEi",
          32u, 0x16645783u)) return 0;
  const uintptr_t original = so_try_find_addr_rx(module,
      "_ZN5match3pad14ThinkUnitFeint4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE");
  uintptr_t *slot = (uintptr_t *)((uint8_t *)module->load_base +
                                 (vt-base) + 0x58u);
  if (*slot != original &&
      !(*slot == (uintptr_t)&native_skill_feint_main &&
        (uintptr_t)native_skill_feint_original == original)) return 0;
  native_skill_feint_original = (void *)original;
  native_skill_controls_reset();
  *slot = (uintptr_t)&native_skill_feint_main;
  native_skill_feint_vptr = vt + 16u;
  scene_runtime_note("native skills", "Directional skills and held-LS RS flicks ready");
  return 1;
}
#endif
