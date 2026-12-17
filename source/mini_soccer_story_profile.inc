#include "story_body_palette.h"
/* Use the stock generic character pipeline for the Story player. The native
 * player ID is a match storage key and must not select its owner's assets. */
static struct {
  void (*draw)(void *, void *);
  bool (*get_appearance)(void *, void *);
  bool (*has_real_face)(void *, uint32_t);
  bool (*match_real_face)(void *, uint32_t, uint32_t);
  bool (*defaults)(void *, uint32_t);
  bool (*skin)(void *, uint32_t *);
  bool (*face)(void *, uint32_t *);
  bool (*hair_no)(void *, uint32_t *);
  bool (*hair_length)(void *, uint32_t *);
  bool (*hair_shape)(void *, uint32_t *);
  void (*set_data)(void *, uint32_t, uint32_t);
  void *(*assign_name)(void *, const char *, size_t);
  void (*load_real)(void *, const char *);
  void (*load_montage)(void *, const char *);
  void (*load_hair)(void *, const char *);
} story_profile_native;

static uint64_t story_profile_match_key;
static __thread uint32_t story_profile_draw_choice;
static __thread uint8_t cyol_draw_skin = UINT8_MAX;
uintptr_t story_profile_montage_resume, story_profile_montage_format;
extern void pes_story_montage_format_hook(void);
const uint16_t story_profile_montage_base_format[] =
    u"SkeletalMesh'/Game/Assets/character/BaseAssets/mon999999_face.mon999999_face'";
static struct {
  uint32_t faces, hairs;
  uint32_t face[MINI_STORY_APPEARANCE_LIMIT];
  uint8_t skin[MINI_STORY_APPEARANCE_LIMIT];
  char hair[MINI_STORY_APPEARANCE_LIMIT][32];
} story_profile_catalog;

static struct {
  void *(*texture_class)(void);
  void *(*load_object)(void *, void *, const uint16_t *, const uint16_t *, unsigned, void *, bool, void *);
  void *(*find_object)(void *, void *, const uint16_t *, bool);
  void (*make_name)(uint64_t *, const char *, unsigned);
  void (*set_texture)(void *, uint64_t, void *);
  void *(*get_texture)(void *, uint64_t);
  void (*native_set_hair)(void *, void *);
} story_hair_native;

static const uint16_t story_hair_path[] =
    u"/Game/Assets/character/StoryAsset/common_hair_parts_color_tablet.common_hair_parts_color_tablet";

static void **mini_story_hair_materials(void *actor, unsigned *count) {
  void **materials;
  unsigned capacity;
  memcpy(&materials, (const uint8_t *)actor + 0x380u, sizeof(materials));
  memcpy(count, (const uint8_t *)actor + 0x388u, sizeof(*count));
  memcpy(&capacity, (const uint8_t *)actor + 0x38cu, sizeof(capacity));
  return *count && *count <= 16u && *count <= capacity ? materials : NULL;
}

static void mini_story_profile_black_hair(void *actor, void *component) {
  if (!story_hair_native.load_object) return;
  unsigned count;
  void **materials = mini_story_hair_materials(actor, &count);
  if (!materials) return;
  void *texture = story_hair_native.load_object(story_hair_native.texture_class(), NULL,
      story_hair_path, NULL, 0, NULL, true, NULL);
  if (!texture) return;
  uint64_t param = 0u;
  story_hair_native.make_name(&param, "HairBaseColor", 1u);
  const uintptr_t *vtable = *(const uintptr_t *const *)component;
  void (*set_material)(void *, unsigned, void *) = (void *)vtable[0x538u / sizeof(uintptr_t)];
  for (unsigned i = 0; i < count; ++i) {
    if (!materials[i]) continue;
    story_hair_native.set_texture(materials[i], param, texture);
    set_material(component, i, materials[i]);
  }
}

static void mini_story_profile_set_hair_texture(void *actor, void *texture) {
  // The deferred stock colour update can follow LoadRealFace. Preserve an
  // override only while the current hair materials still use the Story atlas.
  if (__atomic_load_n(&story_profile_match_key, __ATOMIC_ACQUIRE)) {
    unsigned count;
    void **materials = mini_story_hair_materials(actor, &count);
    if (materials) {
      void *black = story_hair_native.find_object(story_hair_native.texture_class(), NULL,
          story_hair_path, false);
      if (black) {
        uint64_t param = 0u;
        story_hair_native.make_name(&param, "HairBaseColor", 1u);
        for (unsigned i = 0; i < count; ++i)
          if (materials[i] && story_hair_native.get_texture(materials[i], param) == black) return;
      }
    }
  }
  story_hair_native.native_set_hair(actor, texture);
}

static int mini_story_profile_read_catalog(void) {
  struct { char magic[8]; uint32_t faces, hairs; } model, catalog;
  const NxAssetFile mesh = nx_asset_open_production(MINI_PREVIEW_MESH_PATH, MINI_PREVIEW_MESH_LIMIT);
  if (!mesh.file) return 0;
  const int model_ok = nx_asset_read_range(&mesh, 0, &model, sizeof(model)) &&
      !memcmp(model.magic, "FNXSP151", 8u);
  MiniPreviewAsset faces[MINI_STORY_APPEARANCE_LIMIT];
  if (model_ok && model.faces > MINI_STORY_FACE_COUNT && model.faces <= MINI_STORY_APPEARANCE_LIMIT &&
      nx_asset_read_range(&mesh, sizeof(model) + 2u * sizeof(*faces), faces, model.faces * sizeof(*faces))) {
    for (unsigned i = MINI_STORY_FACE_COUNT; i < model.faces; ++i)
      story_profile_catalog.skin[i] = story_body_palette(faces[i].skin);
  }
  fclose(mesh.file);
  if (!model_ok) return 0;
  size_t catalog_size;
  const size_t catalog_limit = sizeof(catalog) + sizeof(story_profile_catalog.face) +
      sizeof(story_profile_catalog.hair);
  unsigned char *data = nx_asset_read_production("StoryPreview/appearance.bin", catalog_limit,
                                                &catalog_size);
  if (!data || catalog_size < sizeof(catalog)) {
    free(data);
    return 0;
  }
  memcpy(&catalog, data, sizeof(catalog));
  const size_t faces_size = (size_t)catalog.faces * sizeof(story_profile_catalog.face[0]);
  const size_t hair_size = (size_t)catalog.hairs * sizeof(story_profile_catalog.hair[0]);
  const int read =
      !memcmp(catalog.magic, "FNXAP158", 8u) && catalog.faces == model.faces && catalog.hairs == model.hairs &&
      catalog.faces >= MINI_STORY_FACE_COUNT && catalog.faces <= MINI_STORY_APPEARANCE_LIMIT &&
      catalog.hairs >= MINI_STORY_HAIR_COUNT && catalog.hairs <= MINI_STORY_APPEARANCE_LIMIT &&
      catalog_size == sizeof(catalog) + faces_size + hair_size;
  if (read) {
    memcpy(story_profile_catalog.face, data + sizeof(catalog), faces_size);
    memcpy(story_profile_catalog.hair, data + sizeof(catalog) + faces_size, hair_size);
  }
  free(data);
  if (!read || story_profile_catalog.face[0]) return 0;
  for (unsigned i = 1; i < catalog.faces; ++i)
    if (!story_profile_catalog.face[i] || story_profile_catalog.face[i] > 9999999u) return 0;
  if (story_profile_catalog.hair[0][0]) return 0;
  for (unsigned i = 1; i < catalog.hairs; ++i) {
    const char *key = story_profile_catalog.hair[i];
    const size_t len = strnlen(key, sizeof(story_profile_catalog.hair[i]));
    if (!len || len == sizeof(story_profile_catalog.hair[i])) return 0;
    for (unsigned j = 0; j < len; ++j) {
      const char c = key[j];
      if ((c < '0' || c > '9') && (c < 'A' || c > 'Z') &&
          (c < 'a' || c > 'z') && c != '_') return 0;
    }
  }
  story_profile_catalog.faces = catalog.faces;
  story_profile_catalog.hairs = catalog.hairs;
  return 1;
}

static int mini_story_profile_model_key(char key[16], unsigned face, unsigned hair) {
  if (face >= story_profile_catalog.faces || hair >= story_profile_catalog.hairs) return 0;
  // CharacterConfig carries a decimal mesh key through its async load queue.
  // The prefix reserves this request for the Story asset loader.
  snprintf(key, 16u, "900%03u%03u", face, hair);
  return 1;
}

static void mini_story_profile_load_model(void *actor, const char *name) {
  if (!actor || !name || strncmp(name, "900", 3u) || strlen(name) != 9u ||
      strspn(name + 3u, "0123456789") != 6u) {
    story_profile_native.load_real(actor, name);
    return;
  }
  const unsigned choice = (unsigned)strtoul(name + 3u, NULL, 10);
  const unsigned face = choice / 1000u, hair = choice % 1000u;
  if (face >= story_profile_catalog.faces || hair >= story_profile_catalog.hairs) {
    story_profile_native.load_montage(actor, "fnx_story_base");
    return;
  }
  if (story_profile_catalog.face[face]) {
    char donor[16];
    snprintf(donor, sizeof(donor), "%u", story_profile_catalog.face[face]);
    story_profile_native.load_real(actor, donor);
  } else story_profile_native.load_montage(actor, "fnx_story_base");

  void *hair_component = NULL;
  memcpy(&hair_component, (const uint8_t *)actor + 0x370u, sizeof(hair_component));
  if (!hair_component) return;
  if (hair) {
    story_profile_native.load_hair(actor, story_profile_catalog.hair[hair]);
    mini_story_profile_black_hair(actor, hair_component);
  } else {
    // Index zero has no mesh in the editor. Remove any hair loaded with the face.
    const uintptr_t *vtable = *(const uintptr_t *const *)hair_component;
    void (*set_mesh)(void *, void *, bool) = (void *)vtable[0x8a0u / sizeof(uintptr_t)];
    void *mesh = NULL;
    memcpy((uint8_t *)actor + 0x378u, &mesh, sizeof(mesh));
    set_mesh(hair_component, NULL, true);
  }
}

static void mini_story_profile_set_key(uint64_t *key, uint32_t id, const MiniStoryPlayer *profile) {
  const uint32_t choice = profile ? 1u + profile->face * MINI_STORY_APPEARANCE_LIMIT + profile->hair : 0u;
  __atomic_store_n(key, choice && id ? ((uint64_t)id << 32) | choice : 0u, __ATOMIC_RELEASE);
}

static void mini_story_profile_bind_match(uint32_t id, const MiniStoryPlayer *profile) {
  mini_story_profile_set_key(&story_profile_match_key, id, profile);
}


static void mini_story_profile_apply(void *record, const MiniStoryPlayer *profile,
    const uint8_t ratings[MINI_STORY_RATING_COUNT]) {
  uint8_t *player = record;
  /* Player::GetName and GetNamePrint use these inline fields with bit 7 clear. */
  player[0xf7] &= 0x7fu;
  snprintf((char *)player + 0x38u, 0x75u - 0x38u, "%s", profile->name);
  size_t length = strnlen(profile->name, 20u);
  while (length && ((unsigned char)profile->name[length] & 0xc0u) == 0x80u) --length;
  snprintf((char *)player + 0x75u, 0x8au - 0x75u, "%.*s", (int)length, profile->name);
  snprintf((char *)player + 0x8au, 0x9fu - 0x8au, "%.*s", (int)length, profile->name);
  story_profile_native.set_data(record, 46u, profile->height);
  story_profile_native.set_data(record, 47u, profile->weight);
  // Verified from PlayerBase::SetWorkFromPesdb and its SetData dispatch.
  static const uint8_t data_kind[MINI_STORY_RATING_COUNT] = {24u, 21u, 20u, 33u, 37u, 34u, 39u, 18u};
  for (unsigned i = 0; i < MINI_STORY_RATING_COUNT; ++i)
    if (ratings[i] >= 40u && ratings[i] <= 99u)
      story_profile_native.set_data(record, data_kind[i], ratings[i]);
}

static void cyol_apply_player(void *record, const CyolPlayer *player) {
  MiniStoryPlayer profile = {.height = player->height, .weight = player->weight};
  snprintf(profile.name, sizeof(profile.name), "%s", player->name);
  uint8_t ratings[MINI_STORY_RATING_COUNT];
  for (unsigned i = 0; i < MINI_STORY_RATING_COUNT; ++i) ratings[i] = player->overall;
  if (story_profile_native.set_data) {
    mini_story_profile_apply(record, &profile, ratings);
  }
}

static void mini_story_profile_draw(void *config, void *load) {
  uint32_t id = 0u;
  if (load) memcpy(&id, (const uint8_t *)load + 4u, sizeof(id));
  const uint64_t key = __atomic_load_n(&story_profile_match_key, __ATOMIC_ACQUIRE);
  const uint32_t previous = story_profile_draw_choice;
  const uint8_t previous_skin = cyol_draw_skin;
  cyol_draw_skin = UINT8_MAX;
  story_profile_draw_choice = id && (uint32_t)(key >> 32) == id ? (uint32_t)key : 0u;
  if (!story_profile_draw_choice) story_profile_draw_choice = cyol_match_player_choice(id, &cyol_draw_skin);
  story_profile_native.draw(config, load);
  if (config && story_profile_draw_choice && story_profile_native.assign_name) {
    const uint32_t choice = story_profile_draw_choice - 1u;
    char model_key[16];
    if (mini_story_profile_model_key(model_key, choice / MINI_STORY_APPEARANCE_LIMIT,
          choice % MINI_STORY_APPEARANCE_LIMIT)) {
      uint8_t *state = config;
      const uint32_t real_face_mode = 0u;
      story_profile_native.assign_name(state + 0x48u, model_key, strlen(model_key));
      memcpy(state + 0x40u, &real_face_mode, sizeof(real_face_mode));
    }
  }
  story_profile_draw_choice = previous;
  cyol_draw_skin = previous_skin;
}

static bool mini_story_profile_get_appearance(void *record, void *output) {
  if (!story_profile_draw_choice) return story_profile_native.get_appearance(record, output);
  const uint32_t choice = story_profile_draw_choice - 1u;
  const uint32_t face_preset = choice / MINI_STORY_APPEARANCE_LIMIT;
  const uint32_t hair_preset = choice % MINI_STORY_APPEARANCE_LIMIT;
  const uint32_t face = face_preset < MINI_STORY_FACE_COUNT ? face_preset : 0u;
  const uint32_t hair = hair_preset < MINI_STORY_HAIR_COUNT ? hair_preset : 0u;
  static const uint8_t skin_presets[] = {3u, 6u, 2u, 4u};
  static const uint8_t hair_shapes[] = {0u, 1u, 2u, 3u};
  static const uint8_t hair_lengths[] = {0u, 1u, 2u, 3u};
  _Alignas(16) uint8_t appearance[0x48] = {0};
  story_profile_native.defaults(appearance, 0u);
  const unsigned tone = face_preset < story_profile_catalog.faces ? story_profile_catalog.skin[face_preset] : 0u;
  uint32_t value = cyol_draw_skin < 6u ? cyol_draw_skin + 1u : (tone ? tone : skin_presets[face]);
  story_profile_native.skin(appearance, &value);
  value = face + 1u;
  story_profile_native.face(appearance, &value);
  value = hair;
  story_profile_native.hair_no(appearance, &value);
  value = hair_shapes[hair];
  story_profile_native.hair_shape(appearance, &value);
  value = hair_lengths[hair];
  story_profile_native.hair_length(appearance, &value);
  return story_profile_native.get_appearance(appearance, output);
}

static bool mini_story_profile_has_real_face(void *mode, uint32_t id) {
  return !story_profile_draw_choice && story_profile_native.has_real_face(mode, id);
}

static bool mini_story_profile_match_real_face(void *mode, uint32_t side, uint32_t order) {
  return !story_profile_draw_choice && story_profile_native.match_real_face(mode, side, order);
}

static void mini_story_profile_install_hair_color(so_module *module, const char *high, const char *low) {
  static const struct { uintptr_t address; size_t size; uint32_t hash; } pins[] = {
    {0x37ec900u,16u,0x21b81aa7u}, {0x3902630u,16u,0x9971111du},
    {0x3815190u,16u,0xbd4cb267u}, {0x38dab20u,16u,0x693ed38fu},
    {0x386fce0u,16u,0x4e463b6au}, {0x38ac620u,16u,0x25169b77u},
    {0x3f05618u,228u,0xb5e6ec40u},
  };
  for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i)
    if (!mini_story_lab_guard(module, pins[i].address, pins[i].size, pins[i].hash)) return;
  const uintptr_t rx = (uintptr_t)module->load_virtbase;
  const uintptr_t original = rx + 0x3f05618u;
  uintptr_t *high_slot = find_vtable_method_slot(module, high, original, 224u);
  uintptr_t *low_slot = find_vtable_method_slot(module, low, original, 224u);
  if (!high_slot || !low_slot) return;
  story_hair_native.texture_class = (void *)(rx + 0x37ec900u);
  story_hair_native.load_object = (void *)(rx + 0x3902630u);
  story_hair_native.find_object = (void *)(rx + 0x3815190u);
  story_hair_native.make_name = (void *)(rx + 0x38dab20u);
  story_hair_native.set_texture = (void *)(rx + 0x386fce0u);
  story_hair_native.get_texture = (void *)(rx + 0x38ac620u);
  story_hair_native.native_set_hair = (void *)original;
  *high_slot = *low_slot = (uintptr_t)mini_story_profile_set_hair_texture;
  scene_runtime_note("mini story profile", "black Story hair material installed");
}

static int mini_story_profile_install_catalog(so_module *module) {
  const uintptr_t rx = (uintptr_t)module->load_virtbase;
  if (!mini_story_lab_guard(module, 0x3f05dfcu, 1240u, 0x9850147au) ||
      !mini_story_lab_guard(module, 0x3f062d4u, 700u, 0xe3463a56u) ||
      !mini_story_lab_guard(module, 0x3f06590u, 716u, 0x8df58aebu) ||
      !mini_story_lab_guard(module, 0x38add40u, 16u, 0x3a62acb7u)) return 0;
  static const char *const classes[] = {
      "_ZTV16APlayerActorHigh", "_ZTV15APlayerActorLow", "_ZTV18APlayerActorLowest"
  };
  uintptr_t *slots[sizeof(classes) / sizeof(classes[0])];
  for (unsigned i = 0; i < sizeof(slots) / sizeof(slots[0]); ++i) {
    if (!so_try_find_addr_rx(module, classes[i])) return 0;
    slots[i] = find_vtable_method_slot(module, classes[i], rx + 0x3f05dfcu, 224u);
    if (!slots[i]) return 0;
  }
  if (!mini_story_profile_read_catalog()) return 0;
  story_profile_native.assign_name = (void *)(rx + 0x38add40u);
  story_profile_native.load_real = (void *)(rx + 0x3f05dfcu);
  story_profile_native.load_montage = (void *)(rx + 0x3f062d4u);
  story_profile_native.load_hair = (void *)(rx + 0x3f06590u);
  story_profile_montage_resume = rx + 0x3f063ccu;
  story_profile_montage_format = rx + 0x7e465d0u;
  hook_arm64((uintptr_t)module->load_base + 0x3f063bcu,
      (uintptr_t)pes_story_montage_format_hook);
  for (unsigned i = 0; i < sizeof(slots) / sizeof(slots[0]); ++i)
    *slots[i] = (uintptr_t)mini_story_profile_load_model;
  FILE *hair_pak = fopen("PesMobile/Content/Paks/PesMobile-StoryHair-Android_ETC1_P.pak", "rb");
  if (hair_pak) {
    fclose(hair_pak);
    mini_story_profile_install_hair_color(module, classes[0], classes[1]);
  }
  return 1;
}

static int mini_story_profile_install(so_module *module) {
  static const struct { uintptr_t address; size_t size; uint32_t hash; } pins[] = {
    {0x7b24ce8u,904u,0x470a0e8bu}, {0x7ae9f00u,40u,0x2bb48e60u},
    {0x7b44350u,88u,0xe017e83eu}, {0x7b442d0u,20u,0xbfe7d6b6u},
    {0x7ae9d4cu,244u,0x6772f940u}, {0x7aeafe4u,32u,0x1192de0cu},
    {0x7aeb018u,32u,0xf1263fc5u}, {0x7aeb7b8u,28u,0x995ebfe4u},
    {0x7aeb41cu,28u,0xc1c764ecu}, {0x7aeb5b8u,32u,0x019f92d4u},
    {0x6d51fccu,5644u,0xc37a9d99u}, {0x6d4b85cu,72u,0x29b19edau},
    {0x3886550u,16u,0xbd2029c6u}, {0x3926c60u,16u,0x1e1df7e8u},
    {0x38355c0u,16u,0xd79e85c4u}, {0x3836ab0u,16u,0x4fcd783fu},
  };
  for (unsigned i = 0u; i < sizeof(pins)/sizeof(pins[0]); ++i) {
    if (mini_story_lab_guard(module, pins[i].address, pins[i].size, pins[i].hash)) continue;
    scene_runtime_note("mini story profile", "native appearance fingerprints rejected");
    return 0;
  }
  const uintptr_t rx = (uintptr_t)module->load_virtbase, rw = (uintptr_t)module->load_base;
  story_profile_native.draw = (void *)(rx + 0x7b24ce8u);
  story_profile_native.get_appearance = (void *)(rx + 0x7ae9f00u);
  story_profile_native.has_real_face = (void *)(rx + 0x7b44350u);
  story_profile_native.match_real_face = (void *)(rx + 0x7b442d0u);
  story_profile_native.defaults = (void *)(rx + 0x7ae9d4cu);
  story_profile_native.skin = (void *)(rx + 0x7aeafe4u);
  story_profile_native.face = (void *)(rx + 0x7aeb018u);
  story_profile_native.hair_no = (void *)(rx + 0x7aeb7b8u);
  story_profile_native.hair_shape = (void *)(rx + 0x7aeb41cu);
  story_profile_native.hair_length = (void *)(rx + 0x7aeb5b8u);
  story_profile_native.set_data = (void *)(rx + 0x6d51fccu);
  hook_arm64(rw + 0x3886550u, (uintptr_t)mini_story_profile_draw);
  hook_arm64(rw + 0x3926c60u, (uintptr_t)mini_story_profile_get_appearance);
  hook_arm64(rw + 0x38355c0u, (uintptr_t)mini_story_profile_has_real_face);
  hook_arm64(rw + 0x3836ab0u, (uintptr_t)mini_story_profile_match_real_face);
  scene_runtime_note("mini story profile", mini_story_profile_install_catalog(module) ?
      "shared editor and match face and hair catalogue installed" :
      "generic face and hair renderer installed; shared catalogue unavailable");
  return 1;
}
