/* Native SoundType and option indices differ for match SFX and commentary.
 * The saved settings are read on the game thread and published as percentages
 * for the render thread. Each edit uses the native sound-settings save path. */
typedef enum {
  PAUSE_AUDIO_COMMENTARY,
  PAUSE_AUDIO_MATCH_SFX,
  PAUSE_AUDIO_MENU_SFX,
  PAUSE_AUDIO_MUSIC,
  PAUSE_AUDIO_COUNT
} PauseAudioOption;

static const struct {
  const char *label;
  uint32_t saved_type, option_type;
} pause_audio_options[PAUSE_AUDIO_COUNT] = {
  {"COMMENTARY VOLUME", 3u, 2u},
  {"MATCH SFX VOLUME", 2u, 3u},
  {"MENU SFX VOLUME", 0u, 0u},
  {"MUSIC VOLUME", 1u, 1u},
};

static float (*pause_audio_get_saved)(uint32_t type);
static void (*pause_audio_save)(uint32_t type, float volume);
static int32_t (*pause_settings_volume)(uint32_t type, float volume);
static uint32_t pause_audio_percent[PAUSE_AUDIO_COUNT] = {100u, 100u, 100u, 100u};
static uint32_t pause_audio_loaded;

static void pause_audio_refresh(void) {
  if (!pause_audio_get_saved) return;
  for (unsigned i = 0; i < PAUSE_AUDIO_COUNT; ++i) {
    const float volume = pause_audio_get_saved(pause_audio_options[i].saved_type);
    const float bounded = isfinite(volume) ? fminf(1.f, fmaxf(0.f, volume)) : 1.f;
    __atomic_store_n(&pause_audio_percent[i], (uint32_t)(bounded * 100.f + .5f),
                     __ATOMIC_RELEASE);
  }
  pause_audio_loaded = 1u;
}

static float pause_audio_match_gain(void) {
  return __atomic_load_n(&pause_audio_percent[PAUSE_AUDIO_MATCH_SFX],
                        __ATOMIC_ACQUIRE) * .01f;
}

static const char *pause_audio_value(unsigned option) {
  static _Thread_local char values[PAUSE_AUDIO_COUNT][8];
  if (option >= PAUSE_AUDIO_COUNT) return "";
  if (!pause_audio_get_saved || !pause_audio_save || !pause_settings_volume)
    return "N/A";
  snprintf(values[option], sizeof(values[option]), "%u%%",
      __atomic_load_n(&pause_audio_percent[option], __ATOMIC_ACQUIRE));
  return values[option];
}

static void pause_audio_adjust(unsigned option, uint32_t action) {
  if (option >= PAUSE_AUDIO_COUNT || !pause_audio_get_saved ||
      !pause_audio_save || !pause_settings_volume) return;
  const uint32_t current = __atomic_load_n(&pause_audio_percent[option],
                                         __ATOMIC_ACQUIRE);
  uint32_t next;
  if (action == PES_PAUSE_INPUT_LEFT) next = current > 10u ? current - 10u : 0u;
  else if (action == PES_PAUSE_INPUT_DECIDE) next = current < 100u ? current + 10u : 0u;
  else next = current < 90u ? current + 10u : 100u;
  if (next > 100u) next = 100u;
  if (next == current) return;
  const float volume = next * .01f;
  const uint32_t saved_type = pause_audio_options[option].saved_type;
  pause_audio_save(saved_type, volume);
  const float saved = pause_audio_get_saved(saved_type);
  if (!isfinite(saved) || fabsf(saved - volume) > .005f) {
    scene_runtime_note("pause audio", "Could not save volume");
    return;
  }
  __atomic_store_n(&pause_audio_percent[option], next, __ATOMIC_RELEASE);
  (void)pause_settings_volume(pause_audio_options[option].option_type, volume);
  if (option == PAUSE_AUDIO_MATCH_SFX)
    mini_soccer_presentation_sync(__atomic_load_n(&pause_settings_chant, __ATOMIC_ACQUIRE));
  if (option == PAUSE_AUDIO_MUSIC)
    custom_playlist_native_volume_changed(volume);
}
