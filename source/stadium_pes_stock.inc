/* Stock AM1 materials are mounted under a separate UE package namespace.
 * Assign only the known pitch/apron/adboard slots on the native components. */
#define PES_STOCK_PATH "/Game/Assets/bg_lighting_PES/"
#define PES_MOD_PATH "/Game/Assets/bg_lighting_AM1/"
static void *(*stadium_pes_material_class)(void);
static void *(*stadium_pes_dynamic_class)(void);
static unsigned (*stadium_pes_material_count)(const void *);
static void *(*stadium_pes_get_material)(const void *, unsigned);
static void (*stadium_pes_set_material)(void *, unsigned, void *);
static const void *(*stadium_pes_outermost)(const void *);
static int stadium_pes_supported;

static const struct { const char *group, *name; } stadium_pes_materials[] = {
#define PES_STOCK_MATERIAL(group, name) {#group, #name},
#include "stadium_pes_materials.inc"
#undef PES_STOCK_MATERIAL
};

static int stadium_pes_material_index(const void *material) {
  char name[96];
  if (!material || !stadium_object_name(material, name)) return -1;
  for (unsigned i = 0; i < sizeof(stadium_pes_materials)/sizeof(stadium_pes_materials[0]); ++i)
    if (!strcmp(name, stadium_pes_materials[i].name)) return (int)i;
  return -1;
}

static int stadium_pes_apply(int enable) {
  if (!stadium_pes_supported || !stadium_world || !*stadium_world) return 0;
  Ue4Array actors = {0};
  stadium_get_actors(*stadium_world, stadium_actor_class(), &actors);
  if (!actors.data || actors.num <= 0 || actors.num > 4096 || actors.max < actors.num) {
    if (actors.data) stadium_engine_free(actors.data);
    return 0;
  }
  struct { void *component, *material; unsigned slot; } edits[64];
  void *loaded[sizeof(stadium_pes_materials)/sizeof(stadium_pes_materials[0])] = {0};
  const void *dynamic_class = stadium_pes_dynamic_class();
  unsigned count = 0, pitch = 0;
  int ok = 1;
  for (int32_t i = 0; ok && i < actors.num; ++i) {
    void *actor = ((void **)actors.data)[i];
    void *component = actor ? stadium_actor_component(actor) : NULL;
    if (!component) continue;
    void *mesh = *(void **)((char *)component + 0x5b0);
    char name[96];
    if (!mesh || !stadium_object_name(mesh, name) ||
        (strcmp(name, "st029_pitch_2") && strcmp(name, "pitch_exLow") &&
         strcmp(name, "mobile_bill_myclub"))) continue;
    const unsigned slots = stadium_pes_material_count(component);
    if (slots > 32u) { ok = 0; break; }
    for (unsigned slot = 0; slot < slots; ++slot) {
      const void *material = stadium_pes_get_material(component, slot);
      if (material && *(void *const *)((const char *)material + 0x10) == dynamic_class)
        memcpy(&material, (const char *)material + 0x90, sizeof(material));
      const int id = stadium_pes_material_index(material);
      if (id < 0) continue;
      pitch += strstr(stadium_pes_materials[id].name, "_Pitch_") != NULL;
      const void *package = stadium_pes_outermost(material);
      if (!package || !stadium_object_name(package, name)) { ok = 0; break; }
      const int stock = !strncmp(name, PES_STOCK_PATH, sizeof(PES_STOCK_PATH) - 1u);
      if (stock == enable) continue;
      if (!loaded[id]) {
        const char *key = stadium_pes_materials[id].name;
        char path[128];
        const int length = snprintf(path, sizeof(path), "%s%s/%s.%s",
            enable ? PES_STOCK_PATH : PES_MOD_PATH, stadium_pes_materials[id].group, key, key);
        if (length <= 0 || (size_t)length >= sizeof(path)) { ok = 0; break; }
        uint16_t wide[128];
        for (int j = 0; j <= length; ++j) wide[j] = (uint8_t)path[j];
        loaded[id] = stadium_load_object(stadium_pes_material_class(), NULL, wide, NULL,
                                         0, NULL, 1, NULL);
      }
      if (!loaded[id] || count == sizeof(edits)/sizeof(edits[0])) { ok = 0; break; }
      edits[count].component = component;
      edits[count].material = loaded[id];
      edits[count++].slot = slot;
    }
  }
  if (ok && (!enable || pitch))
    for (unsigned i = 0; i < count; ++i)
      stadium_pes_set_material(edits[i].component, edits[i].slot, edits[i].material);
  stadium_engine_free(actors.data);
  return ok && (!enable || pitch);
}

#ifndef PESNX_STADIUM_CANARY_HOST_TEST
static int stadium_pes_install(so_module *module) {
  static const struct { uintptr_t offset; size_t bytes; uint32_t hash; } pins[] = {
    {0x5d73aacu,164u,0xa881e0c1u}, {0x5d73014u,168u,0x335c3c0u},
    {0x549d5acu,24u,0x468990e8u}, {0x549d698u,60u,0xb41ea6b7u},
    {0x5438144u,360u,0x4fd01f2eu}, {0x42faf50u,20u,0xbe62ea0fu},
    {0x550d0d4u,264u,0x0228156eu}
  };
  const uintptr_t rw = (uintptr_t)module->load_base, rx = (uintptr_t)module->load_virtbase;
  for (unsigned i = 0; i < sizeof(pins)/sizeof(pins[0]); ++i) {
    if (pins[i].offset > module->load_size || pins[i].bytes > module->load_size - pins[i].offset)
      return 0;
    uint32_t hash = 2166136261u;
    const uint8_t *bytes = (const uint8_t *)(rw + pins[i].offset);
    for (unsigned j = 0; j < pins[i].bytes; ++j) hash = (hash ^ bytes[j]) * 16777619u;
    if (hash != pins[i].hash) return 0;
  }
  stadium_pes_material_class = (void *)(rx + pins[0].offset);
  stadium_pes_dynamic_class = (void *)(rx + pins[1].offset);
  stadium_pes_material_count = (void *)(rx + pins[2].offset);
  stadium_pes_get_material = (void *)(rx + pins[3].offset);
  stadium_pes_set_material = (void *)(rx + pins[4].offset);
  stadium_pes_outermost = (void *)(rx + pins[5].offset);
  return 1;
}
#endif
