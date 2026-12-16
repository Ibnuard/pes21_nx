/* The player compositor draws the selected cloth over skin, then adds the
 * shirt number and name. Its four uniform slots are HOME, HOME GK, AWAY,
 * AWAY GK. Keep the native material and substitute only that cloth draw. */
static void (*cyol_wait_body_original)(void *);
static void (*cyol_canvas_draw_original)(void *, void *const *, const void *);
static void (*cyol_raw_image_init)(void *, uint32_t, uint32_t, uint32_t, uint32_t,
    const void *, uint32_t, uint32_t, uint32_t, uint32_t);
static void (*cyol_raw_image_destroy)(void *);
static uintptr_t cyol_body_cloth_return;
static __thread const CyolKit *cyol_body_kit;
static __thread uint32_t cyol_body_slot;
static __thread struct {
  const CyolKit *kit;
  uint8_t *pixels;
} cyol_body_atlas[4];
static uint32_t cyol_uniform_logged;

static int cyol_publish_team_name(void *match, uint32_t side) {
  const CyolTeam *team = cyol_match_team(side);
  if (!team) return 1;
  uint8_t *native = exhibition_tmpdb_match_get_team(match, &side);
  if (!native) return 0;
  // LinkPesdb imports a 70-byte display name and a four-byte abbreviation.
  snprintf((char *)native + 4u, 0x46u, "%s", team->name);
  memcpy(native + 0x4au, team->code, sizeof(team->code));
  return 1;
}

static void cyol_draw_body_cloth(void *canvas, void *const *source, const void *params) {
  const CyolKit *kit = cyol_body_kit;
  if (kit && (uintptr_t)__builtin_return_address(0) == cyol_body_cloth_return) {
    enum { WIDTH = CYOL_KIT_W, HEIGHT = 512, PITCH = WIDTH * 4, BYTES = PITCH * HEIGHT };
    const unsigned slot = cyol_body_slot;
    uint8_t *pixels = cyol_body_atlas[slot].pixels;
    if (!pixels) {
      pixels = calloc(1, BYTES);
      cyol_body_atlas[slot].pixels = pixels;
    }
    if (pixels) {
      if (cyol_body_atlas[slot].kit != kit) {
        for (size_t i = 0; i < PITCH * CYOL_KIT_H; i += 4u) {
          pixels[i] = kit->pixels[i + 2];
          pixels[i + 1] = kit->pixels[i + 1];
          pixels[i + 2] = kit->pixels[i];
          pixels[i + 3] = kit->pixels[i + 3];
        }
        cyol_body_atlas[slot].kit = kit;
      }
      _Alignas(8) unsigned char raw[0x38];
      cyol_raw_image_init(raw, 2u, WIDTH, HEIGHT, PITCH, pixels, BYTES, 1u, 1u, 0u);
      void *cloth = raw;
      cyol_canvas_draw_original(canvas, &cloth, params);
      cyol_raw_image_destroy(raw);
      if (!(__atomic_fetch_or(&cyol_uniform_logged, 1u << slot, __ATOMIC_RELAXED) & (1u << slot))) {
        char note[80];
        snprintf(note, sizeof(note), "Custom cloth composed side=%u goalkeeper=%u", slot / 2u, slot % 2u);
        scene_runtime_note("custom leagues", note);
      }
      return;
    }
  }
  cyol_canvas_draw_original(canvas, source, params);
}

static void cyol_wait_body(void *model) {
  const CyolKit *previous_kit = cyol_body_kit;
  const unsigned previous_slot = cyol_body_slot;
  uint32_t slot;
  memcpy(&slot, (const unsigned char *)model + 0x8c, sizeof(slot));
  cyol_body_kit = NULL;
  if (slot < 4u) {
    const unsigned side = slot / 2u;
    const unsigned kind = (slot & 1u) ? 2u :
        __atomic_load_n(&cyol_uniform_kind[side], __ATOMIC_ACQUIRE);
    cyol_body_kit = cyol_match_kit(side, kind);
    cyol_body_slot = slot;
  }
  cyol_wait_body_original(model);
  cyol_body_kit = previous_kit;
  cyol_body_slot = previous_slot;
}

static const char *(*cyol_player_label_original)(const void *, const uint32_t *, const void *, unsigned, unsigned);
static const char *(*cyol_team_label_original)(const void *, const uint32_t *, const void *, const void *);
static void (*cyol_team_code_original)(unsigned, void *);
static void *(*cyol_string_assign)(void *, const char *, size_t);

static const char *cyol_player_label(const void *db, const uint32_t *side,
    const void *id, unsigned type, unsigned access) {
  return side && cyol_match_team(*side) ? NULL : cyol_player_label_original(db, side, id, type, access);
}

static const char *cyol_team_label(const void *db, const uint32_t *side,
    const void *type, const void *access) {
  return side && cyol_match_team(*side) ? NULL : cyol_team_label_original(db, side, type, access);
}

static void cyol_team_code(unsigned side, void *name) {
  const CyolTeam *team = cyol_match_team(side);
  if (team) cyol_string_assign(name, team->code, 3u);
  else cyol_team_code_original(side, name);
}

/* Emblems are cached by immutable pack team. The native node keeps the same
 * geometry and animation and borrows the texture for its usual lifetime. */
static void (*cyol_emblem_original)(void *, const void *, unsigned, unsigned, bool, bool, bool);
static void (*cyol_emblem_set)(void *, void *, const void *);
static void *(*cyol_emblem_create)(unsigned, unsigned, unsigned, unsigned, unsigned,
    const void *, unsigned, void *, bool);
static void *cyol_emblem_texture[CYOL_TEAMS];

static void cyol_emblem(void *holder, const void *key, unsigned side, unsigned type,
    bool large, bool flag, bool bordered) {
  const CyolTeam *team = cyol_match_team(side);
  if (team && holder && key) {
    const unsigned index = cyol_team_logo(team->id) - cyol_league_count();
    if (index < CYOL_TEAMS) {
      const char *path = key;
      if (path[0] & 1) memcpy(&path, (const uint8_t *)key + 16u, sizeof(path));
      else path++;
      void *const *vtable = *(void *const *const *)holder;
      void *(*find_node)(void *, const char *) = (void *)vtable[2];
      void *node = path ? find_node(holder, path) : NULL;
      if (node && !cyol_emblem_texture[index]) {
        uint8_t *bgra = malloc(CYOL_LOGO_EDGE * CYOL_LOGO_EDGE * 4u);
        if (bgra) {
          for (unsigned i = 0; i < CYOL_LOGO_EDGE * CYOL_LOGO_EDGE * 4u; i += 4u) {
            bgra[i] = team->logo[i + 2];
            bgra[i + 1] = team->logo[i + 1];
            bgra[i + 2] = team->logo[i];
            bgra[i + 3] = team->logo[i + 3];
          }
          cyol_emblem_texture[index] = cyol_emblem_create(CYOL_LOGO_EDGE, CYOL_LOGO_EDGE,
              1u, 0u, 0u, bgra, CYOL_LOGO_EDGE * CYOL_LOGO_EDGE * 4u, NULL, true);
          free(bgra);
        }
      }
      if (node && cyol_emblem_texture[index]) {
        _Alignas(8) const uint8_t name[24] = {22u, 'c', 'u', 's', 't', 'o', 'm', '_', 'c', 'r', 's', 't'};
        cyol_emblem_set(node, cyol_emblem_texture[index], name);
        return;
      }
    }
  }
  cyol_emblem_original(holder, key, side, type, large, flag, bordered);
}

static int cyol_install_native(so_module *module) {
  static const struct { uintptr_t offset; size_t size; uint32_t hash; } pins[] = {
    {0x6d48248u,28u,0x1fbe7f54u},
    {0x7e11900u,3820u,0x03c0be21u}, {0x3913c10u,16u,0x3723f76bu},
    {0x7802ac8u,3276u,0xc99b0683u}, {0x3884530u,16u,0x010acfb1u},
    {0x7804dbcu,260u,0xbe2645bdu}, {0x7804fc0u,36u,0xa0c316bdu},
    {0x7cb4468u,88u,0x032f132bu}, {0x384f440u,16u,0xe01de99au},
    {0x61ec5f0u,324u,0x9abe3323u},
    {0x6cc1140u,412u,0x7b023db2u}, {0x3849bc0u,16u,0x1d039a09u},
    {0x6cc0e8cu,356u,0xf4279cebu}, {0x3847e70u,16u,0xb4ed261fu},
    {0x7cb4ad0u,248u,0x4adc3fb4u}, {0x3812f40u,16u,0xbf61cff5u},
    {0x69e3e14u,396u,0x5f913d28u}, {0x77d7a6cu,116u,0xe91e7badu},
  };
  for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
    if (!mini_story_lab_guard(module, pins[i].offset, pins[i].size, pins[i].hash)) return 0;
  }
  const uintptr_t rw = (uintptr_t)module->load_base, rx = (uintptr_t)module->load_virtbase;
  cyol_wait_body_original = (void *)(rx + 0x7e11900u);
  cyol_canvas_draw_original = (void *)(rx + 0x7802ac8u);
  cyol_raw_image_init = (void *)(rx + 0x7804dbcu);
  cyol_raw_image_destroy = (void *)(rx + 0x7804fc0u);
  cyol_body_cloth_return = rx + 0x7e11b28u;
  cyol_team_code_original = (void *)(rx + 0x7cb4468u);
  cyol_string_assign = (void *)(rx + 0x61ec5f0u);
  cyol_player_label_original = (void *)(rx + 0x6cc1140u);
  cyol_team_label_original = (void *)(rx + 0x6cc0e8cu);
  cyol_emblem_original = (void *)(rx + 0x7cb4ad0u);
  cyol_emblem_set = (void *)(rx + 0x69e3e14u);
  cyol_emblem_create = (void *)(rx + 0x77d7a6cu);
  hook_arm64(rw + 0x3913c10u, (uintptr_t)cyol_wait_body);
  hook_arm64(rw + 0x3884530u, (uintptr_t)cyol_draw_body_cloth);
  hook_arm64(rw + 0x384f440u, (uintptr_t)cyol_team_code);
  hook_arm64(rw + 0x3849bc0u, (uintptr_t)cyol_player_label);
  hook_arm64(rw + 0x3847e70u, (uintptr_t)cyol_team_label);
  hook_arm64(rw + 0x3812f40u, (uintptr_t)cyol_emblem);
  return 1;
}
