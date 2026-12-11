/* Native graphics controls apply on UE's game thread. The Android display
 * rectangle is configured separately before the engine creates its first view. */
typedef struct {
  uintptr_t vtable;
  int (*get)(void *);
  void (*set)(void *, const uint16_t *, uint32_t);
} VideoCvarType;

static VideoCvarType video_cvar_types[4];
static int (*video_original_sampler_filter)(const void *, const void *);
static void (*video_original_quality)(void *, int);
static void (*video_original_dof)(int);
static unsigned video_native_reapply;

static int video_set_cvar(const char *key, int requested, int *previous) {
  void *manager = stadium_console_manager ? *stadium_console_manager : NULL;
  if (!manager || !stadium_find_cvar || !stadium_cvar_flags) return 0;
  uint16_t name[64] = {0}, value[16] = {0};
  for (unsigned i = 0; key[i]; ++i) name[i] = (unsigned char)key[i];
  void *cvar = stadium_find_cvar(manager, name);
  if (!cvar) return 0;
  const uintptr_t vtable = *(const uintptr_t *)cvar;
  for (unsigned i = 0; i < sizeof(video_cvar_types)/sizeof(*video_cvar_types); ++i) {
    const VideoCvarType *type = &video_cvar_types[i];
    if (vtable != type->vtable || !type->get || !type->set) continue;
    const int before = type->get(cvar);
    if (previous) *previous = before;
    if (requested < 0 || requested == before) return 1;
    char digits[16];
    snprintf(digits, sizeof(digits), "%d", requested);
    for (unsigned j = 0; digits[j]; ++j) value[j] = (unsigned char)digits[j];
    type->set(cvar, value, stadium_cvar_flags(cvar) & 0xff000000u);
    return type->get(cvar) == requested;
  }
  return 0;
}

static int video_sampler_filter(const void *profile, const void *texture) {
  const int native = video_original_sampler_filter(profile, texture);
  const unsigned filter = video_texture_filter_at_boot();
  /* Keep point-sampled data/UI textures. UTexture2D creates its actual GL
   * sampler from this result and the device's anisotropy capability. */
  static const int overrides[] = {0, 1, 2, 4, 4};
  return filter && native != 0 ? overrides[filter] : native;
}

static void video_set_camera_dof(int enabled) {
  const unsigned choice = video_override(VIDEO_DOF);
  video_original_dof(choice ? choice == 2u : enabled);
}

static void video_apply_native_quality(void *controller, int quality) {
  video_original_quality(controller, quality);
  ++video_native_reapply;
}

static void video_native_tick(void) {
  static unsigned last_revision = UINT_MAX, last_quality = UINT_MAX;
  static unsigned last_native = UINT_MAX, last_session = UINT_MAX;
  static int native_dof_quality = -1;
  static unsigned previous_sharpness, previous_bloom;
  static uint64_t last_check;
  const uint64_t now = armGetSystemTick();
  const unsigned revision = video_settings_revision();
  const unsigned quality = __atomic_load_n(&main_menu_video_graphics, __ATOMIC_ACQUIRE);
  const unsigned session = pes_controller_match_hud_session();
  const int changed = revision != last_revision || quality != last_quality ||
      video_native_reapply != last_native || session != last_session;
  if (!changed && armTicksToNs(now - last_check) < 500000000ULL) return;
  last_check = now;

  /* Screen percentage is in addition to window size. Preserve dedicated
   * smaller render passes such as shadow maps and the portrait previews. */
  video_set_cvar("r.ScreenPercentage", 100, NULL);
  video_set_cvar("r.DynamicRes.OperationMode", 0, NULL);

  void *manager = stadium_console_manager ? *stadium_console_manager : NULL;
  if (!manager || !changed) return;
  const unsigned material = video_override(VIDEO_MATERIAL);
  const unsigned shadow = video_override(VIDEO_SHADOWS);
  static const int shadow_levels[] = {0, 0, 2, 4};
  if (video_native_reapply || material || last_revision != UINT_MAX)
    video_set_cvar("r.MaterialQualityLevel", material ? material == 2u : quality == 2u, NULL);
  if (video_native_reapply || shadow || last_revision != UINT_MAX)
    video_set_cvar("r.ShadowQuality", shadow ? shadow_levels[shadow] : quality == 2u ? 4 : 0, NULL);

  const unsigned filter = video_texture_filter_at_boot();
  static const int anisotropy[] = {0, 1, 2, 4, 8};
  if (filter)
    video_set_cvar("r.MaxAnisotropy", anisotropy[filter], NULL);
  const unsigned dof = video_override(VIDEO_DOF);
  if (dof && native_dof_quality < 0)
    video_set_cvar("r.DepthOfFieldQuality", -1, &native_dof_quality);
  if (dof) video_set_cvar("r.DepthOfFieldQuality", dof == 2u ? 1 : 0, NULL);
  else if (native_dof_quality >= 0) {
    video_set_cvar("r.DepthOfFieldQuality", native_dof_quality, NULL);
    native_dof_quality = -1;
  }
  if (video_original_dof && (video_native_reapply || dof ||
                            last_revision != UINT_MAX))
    video_set_camera_dof(quality == 2u);
  const unsigned sharpness = video_sharpness();
  if (video_native_reapply || sharpness || previous_sharpness)
    video_set_cvar("r.Tonemapper.Sharpen", sharpness ? 0 : quality == 2u ? 0 : 1, NULL);
  const unsigned bloom = video_bloom();
  if (video_native_reapply || bloom || previous_bloom)
    video_set_cvar("r.BloomQuality", bloom ? 0 : quality == 2u, NULL);
  previous_sharpness = sharpness;
  previous_bloom = bloom;
  last_revision = revision;
  last_quality = quality;
  last_native = video_native_reapply;
  last_session = session;
}

static void install_video_native(so_module *module) {
  static const char *const types[][3] = {
    {"_ZTV16FConsoleVariableIiE", "_ZNK16FConsoleVariableIiE6GetIntEv", "_ZN16FConsoleVariableIiE3SetEPKDs21EConsoleVariableFlags"},
    {"_ZTV16FConsoleVariableIfE", "_ZNK16FConsoleVariableIfE6GetIntEv", "_ZN16FConsoleVariableIfE3SetEPKDs21EConsoleVariableFlags"},
    {"_ZTV19FConsoleVariableRefIiE", "_ZNK19FConsoleVariableRefIiE6GetIntEv", "_ZN19FConsoleVariableRefIiE3SetEPKDs21EConsoleVariableFlags"},
    {"_ZTV19FConsoleVariableRefIfE", "_ZNK19FConsoleVariableRefIfE6GetIntEv", "_ZN19FConsoleVariableRefIfE3SetEPKDs21EConsoleVariableFlags"},
  };
  for (unsigned i = 0; i < sizeof(types)/sizeof(*types); ++i) {
    video_cvar_types[i].vtable = so_try_find_addr_rx(module, types[i][0]) + 16;
    video_cvar_types[i].get = (void *)so_try_find_addr_rx(module, types[i][1]);
    video_cvar_types[i].set = (void *)so_try_find_addr_rx(module, types[i][2]);
  }
  const uintptr_t base = (uintptr_t)module->load_base;
  const uint32_t quality_plt[] = {0x9002e290, 0xf940c211, 0x91060210, 0xd61f0220};
  const uint32_t dof_plt[] = {0xb002e410, 0xf9418a11, 0x910c4210, 0xd61f0220};
  const uint32_t sampler_plt[] = {0xb002e270, 0xf9403e11, 0x9101e210, 0xd61f0220};
  video_original_quality = (void *)so_try_find_addr_rx(module, "_ZN20APesPlayerController14ExecSetQualityEi");
  video_original_dof = (void *)so_try_find_addr_rx(module, "_ZN23APesPlayerCameraManager9SetUseDofEb");
  video_original_sampler_filter = (void *)so_try_find_addr_rx(module,
      "_ZNK19UTextureLODSettings16GetSamplerFilterEPK8UTexture");
  if (video_original_quality && !memcmp((void *)(base + 0x38dde50), quality_plt, sizeof(quality_plt)))
    hook_arm64(base + 0x38dde50, (uintptr_t)&video_apply_native_quality);
  if (video_original_dof && !memcmp((void *)(base + 0x387a170), dof_plt, sizeof(dof_plt)))
    hook_arm64(base + 0x387a170, (uintptr_t)&video_set_camera_dof);
  if (video_original_sampler_filter && !memcmp((void *)(base + 0x38e3c40), sampler_plt, sizeof(sampler_plt)))
    hook_arm64(base + 0x38e3c40, (uintptr_t)&video_sampler_filter);
}
