#include "mini_soccer_audio.h"
/* Crowd-only audio and visual-only referee policy. Include in ue4_hooks.c.
 * The audio fix also serves ordinary CHANT settings: native option 3 changes
 * Crowd, Stadium_Music, SA AND On_the_Field, so it is not a chant-only control.
 * The experimental visual hook never touches refereeing or match admission. */
static int32_t (*mini_presentation_category_volume)(const char *, float);
static int32_t (*mini_presentation_category_native)(const char *, float);
static int32_t (*mini_presentation_match_audio_init_original)(void);
static float (*mini_presentation_saved_field_gain)(void);
static void (*mini_presentation_refresh_sound)(void);
static uint32_t mini_presentation_chant_preference = 1u;
static uint32_t mini_presentation_audio_valid;
static uint32_t mini_presentation_crowd_enabled;
static uint32_t mini_presentation_audio_mini;
static float mini_presentation_crowd_gain;

/* A native sound-settings reload may write option 3 after match Init. Catch
 * that exact named category at the shared KS PLT; preserve all other buses and
 * every ordinary-mode value, including native error/return behaviour. */
static int32_t mini_presentation_category_filter(const char *category,
                                                 float volume) {
  if ((mini_soccer_active() || !__atomic_load_n(&mini_presentation_chant_preference, __ATOMIC_ACQUIRE)) && category &&
      !strcmp(category, "OptVol_Crowd")) volume = 0.0f;
  const int32_t result = mini_presentation_category_native(category, volume);
  if (!result && category && !strcmp(category, "OptVol_On_the_Field"))
    mini_soccer_audio_field_gain(volume);
  return result;
}

/* Call after changing the ordinary preference or the Mini mode flag. A failed
 * pre-init attempt is not cached: a later match/audio setup can retry it. */
static int mini_soccer_presentation_sync(uint32_t chant_enabled) {
  __atomic_store_n(&mini_presentation_chant_preference, !!chant_enabled,
                   __ATOMIC_RELEASE);
  const uint32_t mini = !!mini_soccer_active();
  const uint32_t enabled = !mini && !!chant_enabled;
  const float gain = enabled ? (mini_presentation_saved_field_gain ?
      mini_presentation_saved_field_gain() : 1.f) : 0.f;
  if (__atomic_load_n(&mini_presentation_audio_valid, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&mini_presentation_crowd_enabled, __ATOMIC_ACQUIRE) == enabled &&
      mini_presentation_crowd_gain == gain &&
      __atomic_load_n(&mini_presentation_audio_mini, __ATOMIC_ACQUIRE) == mini)
    return 1;
  if (!mini_presentation_category_volume ||
      mini_presentation_category_volume("OptVol_Crowd", gain)) {
    __atomic_store_n(&mini_presentation_audio_valid, 0u, __ATOMIC_RELEASE);
    return 0;
  }
  __atomic_store_n(&mini_presentation_crowd_enabled, enabled, __ATOMIC_RELEASE);
  __atomic_store_n(&mini_presentation_audio_mini, mini, __ATOMIC_RELEASE);
  mini_presentation_crowd_gain = gain;
  __atomic_store_n(&mini_presentation_audio_valid, 1u, __ATOMIC_RELEASE);
  return 1;
}

static int32_t mini_presentation_match_audio_init(void) {
  const int32_t result = mini_presentation_match_audio_init_original();
  if (mini_presentation_refresh_sound) mini_presentation_refresh_sound();
  __atomic_store_n(&mini_presentation_audio_valid, 0u, __ATOMIC_RELEASE);
  mini_soccer_presentation_sync(__atomic_load_n(
      &mini_presentation_chant_preference, __ATOMIC_ACQUIRE));
  return result;
}

#if PES_MINI_SOCCER_EXPERIMENT
/* This is the complete, guarded native SetDisp body expressed in C. Replacing
 * its entry also covers the optional wrapper referee's direct function pointer
 * and native entrance officials, without a trampoline or renderer ownership
 * change. The constructor proves HumanKind at +8; 2 is Referee. */
static void mini_presentation_human_set_disp(void *human, uint32_t requested) {
  uint8_t *body = human;
  uint32_t visible = requested & 1u;
  if (mini_soccer_active()) {
    uint32_t kind;
    memcpy(&kind, body + 8u, sizeof(kind));
    if (kind == 2u) visible = 0u;
  }
  body[0x56u] = (uint8_t)visible;
  void *renderer;
  memcpy(&renderer, body + 0x440u, sizeof(renderer));
  if (renderer) {
    uintptr_t *vtable;
    memcpy(&vtable, renderer, sizeof(vtable));
    ((void (*)(void *, uint32_t))vtable[3])(renderer, visible);
  }
}
#endif

#ifndef PESNX_MINI_PRESENTATION_HOST_TEST
static int mini_presentation_guard_bytes(so_module *module, uintptr_t offset,
                                          uint32_t bytes, uint32_t wanted) {
  if (offset > module->load_size || bytes > module->load_size - offset) return 0;
  const uint8_t *data = (const uint8_t *)module->load_base + offset;
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < bytes; ++i) hash = (hash ^ data[i]) * 16777619u;
  return hash == wanted;
}
static uintptr_t mini_presentation_guard_symbol(so_module *module,
    const char *name, uint32_t bytes, uint32_t hash) {
  const uintptr_t base = (uintptr_t)module->load_virtbase;
  const uintptr_t entry = so_try_find_addr_rx(module, name);
  if (!entry || entry < base ||
      !mini_presentation_guard_bytes(module, entry - base, bytes, hash)) return 0;
  return entry;
}

/* DEBUG_LOG may wrap this owned PLT with diagnostic -> filter -> native. It
 * must accept only our exact writer sequence and exact destination, not an
 * arbitrary pre-existing branch owned by another hook. */
static int mini_presentation_category_hook_owned(so_module *module) {
  const uintptr_t offset = 0x37e3c10u;
  if (!module || !module->load_base || offset > module->load_size ||
      16u > module->load_size - offset) return 0;
  uint32_t words[2];
  uintptr_t target;
  const uint8_t *entry = (const uint8_t *)module->load_base + offset;
  memcpy(words, entry, sizeof(words));
  memcpy(&target, entry + 8u, sizeof(target));
  return words[0] == 0x58000051u && words[1] == 0xd61f0220u &&
      target == (uintptr_t)mini_presentation_category_filter;
}

/* Return readiness to the caller's experimental admission gate. Resolve and
 * validate every native dependency before changing any executable entry. */
static int mini_soccer_presentation_install(so_module *module) {
  if (!module || !module->load_base || !module->load_virtbase) return 0;
  const uintptr_t category = mini_presentation_guard_symbol(module,
      "_ZN5sound3sys9Interface17SetCategoryVolumeEPKcf", 28u, 0x60eba5ffu);
  const uintptr_t match_init = mini_presentation_guard_symbol(module,
      "_ZN5sound3sys14MatchInterface4InitEv", 96u, 0x39280b2au);
  const uintptr_t category_native = mini_presentation_guard_symbol(module,
      "_ZN2KS8CInfBase17SetCategoryVolumeEPKcf", 4u, 0x3cb7ff56u);
  if (!category || !match_init || !category_native ||
      !mini_presentation_guard_symbol(module,
          "_ZN2KS8CCtrlBlk17SetCategoryVolumeEPKcf", 68u, 0x108df295u) ||
      !mini_presentation_guard_bytes(module, 0x37e3c10u, 16u, 0xd630e64au) ||
      !mini_presentation_guard_bytes(module, 0x38c4670u, 16u, 0xe793ef43u))
    return 0;
#if PES_MINI_SOCCER_EXPERIMENT
  const uintptr_t display = mini_presentation_guard_symbol(module,
      "_ZN4draw5Human7SetDispEb", 36u, 0x2dc69dd8u);
  if (!display || !mini_presentation_guard_symbol(module,
      "_ZN4draw5HumanC2E9HumanKindRKNS_4load11HumanLoadIdE", 412u, 0xe7a4b349u))
    return 0;
#endif
  mini_presentation_category_volume = (void *)category;
  mini_presentation_category_native = (void *)category_native;
  mini_presentation_match_audio_init_original = (void *)match_init;
  hook_arm64((uintptr_t)module->load_base + 0x37e3c10u,
             (uintptr_t)mini_presentation_category_filter);
  hook_arm64((uintptr_t)module->load_base + 0x38c4670u,
             (uintptr_t)mini_presentation_match_audio_init);
#if PES_MINI_SOCCER_EXPERIMENT
  hook_arm64((uintptr_t)module->load_base + display -
                 (uintptr_t)module->load_virtbase,
             (uintptr_t)mini_presentation_human_set_disp);
#endif
  scene_runtime_note("mini soccer presentation",
      "Crowd-only audio ready; field SFX and referee rules preserved");
  return 1;
}
#endif
