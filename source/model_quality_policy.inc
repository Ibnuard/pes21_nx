/* Only the three actor-class queries and two stadium queries receive overrides.
 * Other quality consumers still see PES's saved preset. The referee can use
 * the lighter class during its own scoped load independently of this setting. */
static uint32_t (*model_native_quality)(void);
static uintptr_t model_player_class_start;
static uintptr_t model_stadium_name_return;
static uintptr_t model_stadium_load_return;
static int model_quality_diagnostic_native;

static uint32_t model_quality_at_call(uint32_t native, uintptr_t caller,
                                      int referee) {
  if (caller == model_stadium_name_return || caller == model_stadium_load_return) {
    const int detail = video_stadium_detail();
    return detail ? (uint32_t)detail : native;
  }
  if (referee) return native == 2u ? 1u : native;
  if (caller == model_player_class_start || caller == model_player_class_start + 0x14 ||
      caller == model_player_class_start + 0x1c) {
    if (model_quality_diagnostic_native) return native;
    const int detail = video_player_detail();
    return detail ? (uint32_t)(detail - 1) : (native == 2u ? 1u : native);
  }
  return native;
}

static __attribute__((noinline)) uint32_t model_quality_query(void) {
  const uintptr_t caller = (uintptr_t)__builtin_return_address(0);
  return model_quality_at_call(model_native_quality(), caller, referee_render_scope);
}

static void install_model_quality_policy(so_module *module) {
  const char *player = "_ZN13UEPlayerModel8LoadImplEv";
  const char *stadium_name = "_ZN14AStadiumLoader8GetFNameEv";
  const char *stadium_load = "_ZN14AStadiumLoader10LoadedCallEv";
  const uintptr_t player_rx = so_try_find_addr_rx(module, player);
  const uintptr_t stadium_name_rx = so_try_find_addr_rx(module, stadium_name);
  const uintptr_t stadium_load_rx = so_try_find_addr_rx(module, stadium_load);
  model_native_quality = (void *)so_try_find_addr_rx(module, "_ZN8UESystem3Env10GetQualityEv");
  if (!player_rx || !stadium_name_rx || !stadium_load_rx || !model_native_quality) return;

  const uintptr_t quality_plt = (uintptr_t)module->load_base + 0x3860db0;
  static const uint32_t expected_plt[] = {0xd002e470, 0xf9449a11, 0x9124c210, 0xd61f0220};
  const uint32_t *player_code = (const uint32_t *)so_find_addr(module, player);
  const uint32_t *name_code = (const uint32_t *)so_find_addr(module, stadium_name);
  const uint32_t *load_code = (const uint32_t *)so_find_addr(module, stadium_load);
  if (memcmp((const void *)quality_plt, expected_plt, sizeof(expected_plt)) ||
      player_code[0xa4/4] != 0x97e55607 || player_code[0xb8/4] != 0x97e55602 ||
      player_code[0xc0/4] != 0x97e55600 || name_code[0x3c/4] != 0x97e5643c ||
      load_code[0x30/4] != 0x97e563d8) {
    scene_runtime_note("model quality", "Native selectors unavailable");
    return;
  }
  model_player_class_start = player_rx + 0xa8;
  model_stadium_name_return = stadium_name_rx + 0x40;
  model_stadium_load_return = stadium_load_rx + 0x34;
#ifdef NEAR_CAMERA_TRACE
  model_quality_diagnostic_native = pes_gl_probe_native_player_class();
#endif
  hook_arm64(quality_plt, (uintptr_t)&model_quality_query);
  scene_runtime_note("model quality", "Separate player and stadium detail selectors ready");
}
