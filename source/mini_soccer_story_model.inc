/* The Mobile model studio owns shared camera, human and uniform resources.
 * Run its single-model path on the menu thread with no match scene present. */
static struct {
  void *(*create)(const void *, const bool *);
  bool (*prepare)(void *, const void *, const void *, uint16_t, bool);
  bool (*update)(void *);
  void (*destroy)(void *);
  const void *(*player)(const void *, uint64_t);
  const void *(*team)(const void *, const uint32_t *);
  void (*set_data)(void *, uint32_t, uint32_t);
  void *(*loader)(void);
  void *(*uniform)(void);
  void *(*renderer)(void);
  const void *(*stadium_model)(const void *);
  int (*quality)(void);
  void (*set_quality)(int);
  bool (*debug_display)(void);
  void (*set_debug_display)(bool);
  uintptr_t bridge_quality;
} story_model_native;

static void *story_model_object;
static uint64_t story_model_started_ms;
static uint32_t story_model_state;
static uint32_t story_model_buttons;
static int story_model_old_quality;
static bool story_model_old_debug;

PesStoryModelState pes_story_model_state(void) {
  return __atomic_load_n(&story_model_state, __ATOMIC_ACQUIRE);
}

static void mini_story_model_close(const char *reason) {
  __atomic_store_n(&story_model_state, PES_STORY_MODEL_OFF, __ATOMIC_RELEASE);
  story_model_native.destroy(story_model_object);
  story_model_object = NULL;
  story_model_native.set_quality(story_model_old_quality);
  story_model_native.set_debug_display(story_model_old_debug);
  scene_runtime_note("mini story model", reason);
}

static void mini_story_model_open(uint32_t buttons) {
  MiniStoryView view;
  competition_frontend_story_view(&view);
  if (competition_frontend_state() != COMPETITION_FRONTEND_MINI_STORY ||
      (view.page != MINI_STORY_SHIRT && view.page != MINI_STORY_HUB)) return;

  const char *failure = NULL;
  const void *team = NULL;
  const uint8_t *player = NULL;
  void *bridge = main_menu_get_ue_bridge ? main_menu_get_ue_bridge() : NULL;
  uintptr_t *bridge_table = NULL;
  if (bridge) memcpy(&bridge_table, bridge, sizeof(bridge_table));
  if (!story_model_native.create || !bridge_table ||
      bridge_table[0x178u / sizeof(uintptr_t)] != story_model_native.bridge_quality ||
      !pes_main_menu_controller_active() || pes_controller_native_pad_lab_active() ||
      __atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) ||
      !story_model_native.loader() || story_model_native.uniform() ||
      story_model_native.stadium_model(story_model_native.renderer())) {
    failure = "shared renderer unavailable";
  } else {
    const ExhibitionMasterRoster *roster = exhibition_find_roster(view.club);
    void *manager = exhibition_tmpdb_manager_get_instance
        ? exhibition_tmpdb_manager_get_instance() : NULL;
    void *common_work = NULL;
    if (manager) memcpy(&common_work, (uint8_t *)manager + 64u, sizeof(common_work));
    const uint32_t team_id = exhibition_native_team_id(view.club);
    if (common_work && roster && team_id && exhibition_get_player_id_by_unique_id) {
      team = story_model_native.team(common_work, &team_id);
      uint32_t found_team_id = 0u;
      if (team) memcpy(&found_team_id, team, sizeof(found_team_id));
      if (found_team_id != team_id) team = NULL;
      for (uint32_t i = 1u; team && !player && i < roster->player_count; ++i) {
        const uint32_t unique_id = roster->player_unique_ids[i];
        if (!unique_id || !exhibition_roster_player_allowed(roster, unique_id)) continue;
        const uint64_t key = exhibition_get_player_id_by_unique_id(&unique_id);
        if ((uint32_t)(key >> 32) != unique_id) continue;
        const uint8_t *sample = story_model_native.player(common_work, key);
        uint32_t found_id = 0u;
        if (sample) memcpy(&found_id, sample + 0x30u, sizeof(found_id));
        if (found_id == unique_id) player = sample;
      }
    }
    if (!player) failure = "club model source unavailable";
  }
  if (failure) {
    scene_runtime_note("mini story model", failure);
    competition_frontend_story_notice("3D PREVIEW UNAVAILABLE");
    return;
  }

  /* The stock capture path copies the same packed 0x120-byte player value.
   * Fields 46 and 47 are the native height and weight labels used by draw. */
  _Alignas(16) uint8_t sample[0x120];
  memcpy(sample, player, sizeof(sample));
  story_model_native.set_data(sample, 46u, view.player.height);
  story_model_native.set_data(sample, 47u, view.player.weight);
  _Alignas(8) unsigned char name[24];
  exhibition_make_short_string(name, "StoryModel");
  const bool debug_window = false;
  story_model_old_quality = story_model_native.quality();
  story_model_old_debug = story_model_native.debug_display();
  story_model_object = story_model_native.create(name, &debug_window);
  if (!story_model_object) {
    competition_frontend_story_notice("3D PREVIEW UNAVAILABLE");
    return;
  }
  if (!story_model_native.prepare(story_model_object, team, sample, view.player.shirt, true)) {
    mini_story_model_close("model preparation declined");
    competition_frontend_story_notice("3D PREVIEW UNAVAILABLE");
    return;
  }
  competition_frontend_story_notice("");
  competition_frontend_discard_input(buttons);
  story_model_buttons = buttons;
  story_model_started_ms = main_menu_focus_now_ms();
  __atomic_store_n(&story_model_state, PES_STORY_MODEL_LOADING, __ATOMIC_RELEASE);
  scene_runtime_note("mini story model", "single club model requested");
}

static int mini_story_model_frame(uint32_t buttons) {
  if (!story_model_object) return 0;
  const uint32_t pressed = buttons & ~story_model_buttons;
  story_model_buttons = buttons;
  competition_frontend_discard_input(buttons);
  competition_frontend_pad_event(buttons, 0u);
  if ((pressed & 1u) ||
      competition_frontend_state() != COMPETITION_FRONTEND_MINI_STORY ||
      !pes_main_menu_controller_active()) {
    mini_story_model_close("preview released");
    return 1;
  }
  if (story_model_native.update(story_model_object)) {
    if (pes_story_model_state() == PES_STORY_MODEL_LOADING) {
      __atomic_store_n(&story_model_state, PES_STORY_MODEL_READY, __ATOMIC_RELEASE);
      scene_runtime_note("mini story model", "native model and camera ready");
    }
  } else if (pes_story_model_state() == PES_STORY_MODEL_LOADING &&
             main_menu_focus_now_ms() - story_model_started_ms >= 25000u) {
    uint32_t stage;
    memcpy(&stage, (const uint8_t *)story_model_object + 0x300u, sizeof(stage));
    char message[64];
    snprintf(message, sizeof(message), "preview load timed out at native stage %u", stage);
    mini_story_model_close(message);
    competition_frontend_story_notice("3D PREVIEW COULD NOT LOAD");
  }
  return 1;
}

static void mini_story_model_install(so_module *module) {
  static const struct { uintptr_t address; size_t size; uint32_t hash; } pins[] = {
    {0x7d9ea3cu,56u,0xe8f9eb82u}, {0x7d9f570u,580u,0x0b4bbfeau},
    {0x7d9e778u,332u,0xe3e4e937u}, {0x7d9ea74u,1100u,0x512d975du},
    {0x7d9eec0u,1528u,0x8ead6365u}, {0x7d9f8d4u,24u,0xee708d46u},
    {0x7d9f7b4u,288u,0xc9f05337u}, {0x6d41744u,468u,0xcf6b2b6bu},
    {0x6d41fdcu,368u,0xf31437e6u}, {0x6d51fccu,5644u,0xc37a9d99u},
    {0x7b26338u,16u,0x9e2fa452u}, {0x7b44b44u,16u,0xdb1d6040u},
    {0x3f070f8u,80u,0x8a424613u}, {0x3f0735cu,8u,0x010c4d0eu},
    {0x61b8e1cu,12u,0xdcc96f8cu},
    {0x3f1e064u,8u,0xafdde6f1u}, {0x3f1b4ecu,16u,0xb268216du},
    {0x3f1b4fcu,16u,0x2e36ee83u}, {0x75aa550u,12u,0xbb413ef5u},
    {0x75aa55cu,16u,0xf1e0f71eu},
  };
  for (unsigned i = 0u; i < sizeof(pins)/sizeof(pins[0]); ++i) {
    if (mini_story_lab_guard(module, pins[i].address, pins[i].size, pins[i].hash)) continue;
    scene_runtime_note("mini story model", "native fingerprints rejected");
    return;
  }
  const uintptr_t rx = (uintptr_t)module->load_virtbase;
  story_model_native.create = (void *)(rx + 0x7d9ea3cu);
  story_model_native.prepare = (void *)(rx + 0x7d9ea74u);
  story_model_native.update = (void *)(rx + 0x7d9eec0u);
  story_model_native.destroy = (void *)(rx + 0x7d9f8d4u);
  story_model_native.player = (void *)(rx + 0x6d41744u);
  story_model_native.team = (void *)(rx + 0x6d41fdcu);
  story_model_native.set_data = (void *)(rx + 0x6d51fccu);
  story_model_native.loader = (void *)(rx + 0x7b26338u);
  story_model_native.uniform = (void *)(rx + 0x7b44b44u);
  story_model_native.renderer = (void *)(rx + 0x3f070f8u);
  story_model_native.stadium_model = (void *)(rx + 0x3f0735cu);
  story_model_native.quality = (void *)(rx + 0x3f1b4ecu);
  story_model_native.set_quality = (void *)(rx + 0x3f1b4fcu);
  story_model_native.debug_display = (void *)(rx + 0x75aa550u);
  story_model_native.set_debug_display = (void *)(rx + 0x75aa55cu);
  story_model_native.bridge_quality = rx + 0x3f1e064u;
  competition_frontend_story_set_model_preview(1);
  scene_runtime_note("mini story model", "native fingerprints passed");
}
