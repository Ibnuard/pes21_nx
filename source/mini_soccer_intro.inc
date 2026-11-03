/* Only the experimental build installs this adapter. The small local table
 * adds the preserved Mobile entrance; ordinary entrance scene 0x10001 and
 * native Start/End, Skip, camera and FPS lifecycles are unchanged. */
#if PES_MINI_SOCCER_EXPERIMENT
#include "mini_soccer_intro_data.h"
static unsigned char mini_intro_table[MINI_INTRO_TABLE_BYTES];
static uint32_t mini_intro_loaded;
static void (*mini_intro_setup_original)(void *);
static void (*mini_intro_scene_original)(void *);
static void *(*mini_intro_alloc)(uint32_t, uint32_t);
static void (*mini_intro_free)(void *);
static uint64_t (*mini_intro_file_size)(void *);
static void *(*mini_intro_file_body)(void *);

static uint32_t mini_intro_hash(const void *data, size_t size) {
  const unsigned char *bytes = data;
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 16777619u;
  return hash;
}
static void mini_intro_setup(void *body) {
  /* SceneCutTableDataBody +0x178 is the typed bank, not a scene identifier.
   * Its loader consumes +0x78/+0x80 through BasicFree and releases +0x70.
   * Never pass a wrapper/static allocation to that native ownership path. */
  if (body && *(uint32_t *)((uint8_t *)body + 0x178) == 1u) {
    __atomic_store_n(&mini_intro_loaded, 0, __ATOMIC_RELEASE);
    void **memory = (void **)((uint8_t *)body + 0x78);
    void *file = *(void **)((uint8_t *)body + 0x70);
    uint64_t size = *memory ? *(uint64_t *)((uint8_t *)body + 0x80) :
                    (file ? mini_intro_file_size(file) : 0);
    const void *source = *memory ? *memory : (file ? mini_intro_file_body(file) : NULL);
    /* Both sys::File and BinDataBody's native-owned memory path are valid.
     * Allocate first: on failure the original parser still owns intact input. */
    if (source && size == MINI_INTRO_ORIGINAL_BYTES &&
        mini_intro_hash(source, (size_t)size) == MINI_INTRO_ORIGINAL_FNV) {
      void *copy = mini_intro_alloc(MINI_INTRO_TABLE_BYTES, 0);
      if (copy) {
        memcpy(copy, mini_intro_table, sizeof(mini_intro_table));
        if (*memory) mini_intro_free(*memory);
        *memory = copy;
        *(uint64_t *)((uint8_t *)body + 0x80) = sizeof(mini_intro_table);
        mini_intro_setup_original(body);
        __atomic_store_n(&mini_intro_loaded, 1, __ATOMIC_RELEASE);
        scene_runtime_note("mini soccer intro", "Native and walkout scenes loaded in separate entries");
        return;
      }
    }
    scene_runtime_note("mini soccer intro", "Entrance table identity/ownership mismatch; stock scene unavailable");
  }
  mini_intro_setup_original(body);
}
static void mini_intro_scene(void *entrance) {
  mini_intro_scene_original(entrance);
  if (!mini_soccer_active()) return;
  if (!entrance || !__atomic_load_n(&mini_intro_loaded, __ATOMIC_ACQUIRE) ||
      !*(void **)((uint8_t *)entrance + 8)) {
    fatal_error("MINI SOCCER INTRO UNAVAILABLE\n\n"
        "Install the matching MiniSoccer folder with this experimental build.\n"
        "See scene-runtime.log for the entrance check.");
    return;
  }
  **(uint32_t **)((uint8_t *)entrance + 8) = 0x10002u;
  scene_runtime_note("mini soccer intro", "Stock Mobile entrance selected for Mini Soccer");
}

#ifndef PESNX_MINI_SOCCER_INTRO_HOST_TEST
static uintptr_t *mini_intro_vtable_slot(so_module *module, const char *name,
                                         uintptr_t method, size_t span) {
  const uintptr_t base = (uintptr_t)module->load_virtbase;
  const uintptr_t table = so_try_find_addr_rx(module, name);
  if (!table || table < base || module->load_size < span ||
      table - base > module->load_size - span) return NULL;
  uintptr_t *words = (void *)((uintptr_t)module->load_base + table - base);
  for (unsigned i = 2; i < span / sizeof(uintptr_t); ++i)
    if (words[i] == method) return words + i;
  return NULL;
}
static void mini_soccer_intro_install(so_module *module) {
  mini_soccer_set_capability(MINI_SOCCER_CAP_INTRO, 0);
  FILE *file = fopen("MiniSoccer/entrance.bin", "rb");
  if (!file) return;
  int valid = fread(mini_intro_table, 1, sizeof(mini_intro_table), file) == sizeof(mini_intro_table);
  valid = valid && fgetc(file) == EOF && !ferror(file);
  if (fclose(file) != 0) valid = 0;
  if (!valid || mini_intro_hash(mini_intro_table, sizeof(mini_intro_table)) != MINI_INTRO_TABLE_FNV) return;
#define MINI_INTRO_BIND(target, symbol, size, hash) do { \
  target = (void *)mini_pitch_guard_symbol(module, symbol, size, hash); \
  if (!target) return; \
} while (0)
  MINI_INTRO_BIND(mini_intro_setup_original,
      "_ZN7fixdemo21SceneCutTableDataBody9SetupDataEv", 5408u, 0x4a42c4d7u);
  MINI_INTRO_BIND(mini_intro_scene_original,
      "_ZN15FixDemoEntrance10SetSceneIdEv", 32u, 0x44702576u);
  MINI_INTRO_BIND(mini_intro_alloc, "BasicMalloc", 128u, 0x6baa2333u);
  MINI_INTRO_BIND(mini_intro_free, "BasicFree", 84u, 0x116c6d89u);
  MINI_INTRO_BIND(mini_intro_file_size, "_ZN3sys4File7GetSizeEv", 44u, 0x309ef84du);
  MINI_INTRO_BIND(mini_intro_file_body, "_ZN3sys4File7GetBodyEv", 44u, 0x6b0cdd8eu);
#undef MINI_INTRO_BIND
  uintptr_t *setup = mini_intro_vtable_slot(module, "_ZTVN7fixdemo21SceneCutTableDataBodyE",
      (uintptr_t)mini_intro_setup_original, 80u);
  uintptr_t *scene = mini_intro_vtable_slot(module, "_ZTV15FixDemoEntrance",
      (uintptr_t)mini_intro_scene_original, 232u);
  if (!setup || !scene) return;
  *setup = (uintptr_t)mini_intro_setup;
  *scene = (uintptr_t)mini_intro_scene;
  mini_soccer_set_capability(MINI_SOCCER_CAP_INTRO, 1);
}
#endif
#endif
