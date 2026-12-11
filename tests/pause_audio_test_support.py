"""Shared native saved-volume stub for the existing pause input probes."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

AUDIO_SUPPORT = r'''
#include <math.h>
static float saved_audio[4] = {1.f, 1.f, 1.f, 1.f};
static unsigned saved_calls, saved_kind, playlist_volume_calls;
static float playlist_volume_value;
static int save_failed;
static float audio_get(uint32_t kind) { assert(kind < 4); return saved_audio[kind]; }
static void audio_save(uint32_t kind, float value) {
  assert(kind < 4); ++saved_calls; saved_kind = kind;
  if (!save_failed) saved_audio[kind] = value;
}
static void custom_playlist_native_volume_changed(float value) {
  ++playlist_volume_calls; playlist_volume_value = value;
}
static void scene_runtime_note(const char *area, const char *message) {
  assert(!strcmp(area, "pause audio") && message && *message);
}
''' + (ROOT / 'source/pause_audio_settings.inc').read_text() + r'''
static void pause_audio_test_reset(void) {
  for (unsigned i=0; i<4; ++i) saved_audio[i] = 1.f;
  pause_audio_get_saved = audio_get;
  pause_audio_save = audio_save;
  pause_settings_volume = set_volume;
  pause_audio_refresh();
  saved_calls = playlist_volume_calls = 0;
  save_failed = 0;
}
'''
